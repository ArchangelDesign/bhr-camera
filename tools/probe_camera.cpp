// Temporary diagnostic tool: dumps camera devices and their native media types.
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
    if (IsEqualGUID(g, MFVideoFormat_RGB565)) return L"RGB565";
    if (IsEqualGUID(g, MFVideoFormat_NV12)) return L"NV12";
    if (IsEqualGUID(g, MFVideoFormat_YUY2)) return L"YUY2";
    if (IsEqualGUID(g, MFVideoFormat_UYVY)) return L"UYVY";
    if (IsEqualGUID(g, MFVideoFormat_YV12)) return L"YV12";
    if (IsEqualGUID(g, MFVideoFormat_I420)) return L"I420";
    if (IsEqualGUID(g, MFVideoFormat_MJPG)) return L"MJPG";
    if (IsEqualGUID(g, MFVideoFormat_H264)) return L"H264";
    static wchar_t buf[64];
    swprintf_s(buf, L"{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
               g.Data1, g.Data2, g.Data3,
               g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
               g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return buf;
}

int wmain() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(MFStartup(MF_VERSION))) {
        printf("MFStartup failed\n");
        return 1;
    }

    IMFAttributes* attrs = nullptr;
    MFCreateAttributes(&attrs, 1);
    attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                   MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);

    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    HRESULT hr = MFEnumDeviceSources(attrs, &devices, &count);
    attrs->Release();
    if (FAILED(hr)) {
        printf("MFEnumDeviceSources failed 0x%08X\n", hr);
        return 1;
    }

    printf("Found %u video device(s)\n\n", count);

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
        hr = MFCreateDeviceSource(sa, &source);
        sa->Release();

        if (FAILED(hr) || !source) {
            printf("    could not open device 0x%08X\n\n", hr);
            devices[i]->Release();
            continue;
        }

        IMFSourceReader* reader = nullptr;
        hr = MFCreateSourceReaderFromMediaSource(source, nullptr, &reader);
        if (SUCCEEDED(hr) && reader) {
            DWORD stream = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;
            for (DWORD t = 0;; ++t) {
                IMFMediaType* mt = nullptr;
                hr = reader->GetNativeMediaType(stream, t, &mt);
                if (FAILED(hr) || !mt) {
                    if (mt) mt->Release();
                    break;
                }

                UINT32 w = 0, h = 0, num = 0, den = 0;
                GUID sub = GUID_NULL;
                UINT32 stride = 0;
                UINT32 interlaced = 0;
                MFGetAttributeSize(mt, MF_MT_FRAME_SIZE, &w, &h);
                mt->GetGUID(MF_MT_SUBTYPE, &sub);
                MFGetAttributeRatio(mt, MF_MT_FRAME_RATE, &num, &den);
                mt->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride);
                if (FAILED(mt->GetUINT32(MF_MT_INTERLACE_MODE, &interlaced))) interlaced = 0;

                wprintf(L"    %2u  %5ux%-5u @ %6.2f fps  %-8s stride=%-7d interlace=%u\n",
                        t, w, h, den ? (double)num / den : 0.0, SubtypeName(sub),
                        (int)(INT32)stride, interlaced);
                mt->Release();
            }
            reader->Release();
        } else {
            printf("    could not create source reader 0x%08X\n", hr);
        }

        source->Shutdown();
        source->Release();
        printf("\n");
        devices[i]->Release();
    }

    CoTaskMemFree(devices);
    MFShutdown();
    CoUninitialize();
    return 0;
}
