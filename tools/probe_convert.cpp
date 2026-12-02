// Temporary diagnostic: tests whether RGB32 output conversion is available.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mfobjects.h>
#include <stdio.h>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")

static const wchar_t* SubtypeName(REFGUID g) {
    if (IsEqualGUID(g, MFVideoFormat_RGB32)) return L"RGB32";
    if (IsEqualGUID(g, MFVideoFormat_ARGB32)) return L"ARGB32";
    if (IsEqualGUID(g, MFVideoFormat_RGB24)) return L"RGB24";
    if (IsEqualGUID(g, MFVideoFormat_NV12)) return L"NV12";
    if (IsEqualGUID(g, MFVideoFormat_YUY2)) return L"YUY2";
    if (IsEqualGUID(g, MFVideoFormat_UYVY)) return L"UYVY";
    if (IsEqualGUID(g, MFVideoFormat_MJPG)) return L"MJPG";
    static wchar_t buf[64];
    swprintf_s(buf, L"{%08X}", g.Data1);
    return buf;
}

int wmain() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION);

    IMFAttributes* attrs = nullptr;
    MFCreateAttributes(&attrs, 1);
    attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                   MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);

    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    MFEnumDeviceSources(attrs, &devices, &count);
    attrs->Release();

    for (UINT32 i = 0; i < count; ++i) {
        wchar_t name[512] = {};
        UINT32 nameLen = 0;
        devices[i]->GetString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, name, 512, &nameLen);
        wchar_t link[1024] = {};
        UINT32 linkLen = 0;
        devices[i]->GetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, link, 1024, &linkLen);

        wprintf(L"[%u] %s\n", i, name);

        IMFAttributes* sa = nullptr;
        MFCreateAttributes(&sa, 2);
        sa->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                    MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        sa->SetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, link);

        IMFMediaSource* source = nullptr;
        HRESULT hr = MFCreateDeviceSource(sa, &source);
        sa->Release();
        if (FAILED(hr) || !source) {
            printf("    open failed 0x%08X\n\n", hr);
            devices[i]->Release();
            continue;
        }

        IMFAttributes* ra = nullptr;
        MFCreateAttributes(&ra, 2);
        ra->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
        ra->SetUINT32(MF_READWRITE_DISABLE_CONVERTERS, FALSE);

        IMFSourceReader* reader = nullptr;
        hr = MFCreateSourceReaderFromMediaSource(source, ra, &reader);
        ra->Release();

        if (FAILED(hr) || !reader) {
            printf("    reader failed 0x%08X\n\n", hr);
            source->Shutdown();
            source->Release();
            devices[i]->Release();
            continue;
        }

        DWORD stream = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;

        IMFMediaType* native = nullptr;
        reader->GetNativeMediaType(stream, 0, &native);
        UINT32 w = 0, h = 0;
        GUID sub = GUID_NULL;
        MFGetAttributeSize(native, MF_MT_FRAME_SIZE, &w, &h);
        native->GetGUID(MF_MT_SUBTYPE, &sub);

        wprintf(L"    native[0]: %ux%u %s\n", w, h, SubtypeName(sub));

        hr = reader->SetCurrentMediaType(stream, nullptr, native);
        wprintf(L"    set native: 0x%08X\n", hr);

        // Now try to request RGB32 output at the same size
        IMFMediaType* out = nullptr;
        MFCreateMediaType(&out);
        out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        MFSetAttributeSize(out, MF_MT_FRAME_SIZE, w, h);
        hr = reader->SetCurrentMediaType(stream, nullptr, out);
        out->Release();
        wprintf(L"    set RGB32 output: 0x%08X  (%s)\n", hr, SUCCEEDED(hr) ? L"OK" : L"FAILED");

        IMFMediaType* cur = nullptr;
        if (SUCCEEDED(reader->GetCurrentMediaType(stream, &cur)) && cur) {
            UINT32 cw = 0, ch = 0;
            GUID csub = GUID_NULL;
            UINT32 stride = 0;
            MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &cw, &ch);
            cur->GetGUID(MF_MT_SUBTYPE, &csub);
            cur->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride);
            wprintf(L"    current type: %ux%u %s stride=%d\n",
                    cw, ch, SubtypeName(csub), (int)(INT32)stride);
            cur->Release();
        }

        // Read a sample to confirm buffer size
        DWORD si = 0, flags = 0;
        LONGLONG ts = 0;
        IMFSample* sample = nullptr;
        hr = reader->ReadSample(stream, 0, &si, &flags, &ts, &sample);
        if (SUCCEEDED(hr) && sample) {
            IMFMediaBuffer* buf = nullptr;
            sample->GetBufferByIndex(0, &buf);
            if (buf) {
                DWORD cur2 = 0;
                buf->GetCurrentLength(&cur2);
                wprintf(L"    sample buffer length: %u bytes (flags=0x%X)\n", cur2, flags);
                buf->Release();
            }
            sample->Release();
        } else {
            wprintf(L"    ReadSample failed 0x%08X (flags=0x%X)\n", hr, flags);
        }

        reader->Release();
        source->Shutdown();
        source->Release();
        devices[i]->Release();
        printf("\n");
    }

    CoTaskMemFree(devices);
    MFShutdown();
    CoUninitialize();
    return 0;
}
