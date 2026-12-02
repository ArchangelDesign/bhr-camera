// Temporary diagnostic: captures one frame from a device using the same pipeline
// as the app (pick native mode -> request RGB32) and writes it to a BMP file.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mfobjects.h>
#include <stdio.h>
#include <vector>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")

static bool SaveBmp(const wchar_t* path, const BYTE* bgra, int w, int h) {
    BITMAPFILEHEADER fh = {};
    BITMAPINFOHEADER ih = {};
    int rowSize = w * 3;
    int pad = (4 - (rowSize % 4)) % 4;
    int dataSize = (rowSize + pad) * h;

    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + dataSize;

    ih.biSize = sizeof(ih);
    ih.biWidth = w;
    ih.biHeight = h;  // positive = bottom-up
    ih.biPlanes = 1;
    ih.biBitCount = 24;
    ih.biCompression = BI_RGB;
    ih.biSizeImage = dataSize;

    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"wb") != 0 || !f) return false;

    fwrite(&fh, sizeof(fh), 1, f);
    fwrite(&ih, sizeof(ih), 1, f);

    std::vector<BYTE> row(rowSize + pad, 0);
    for (int y = h - 1; y >= 0; --y) {  // BMP rows go bottom-up
        const BYTE* src = bgra + (size_t)y * w * 4;
        for (int x = 0; x < w; ++x) {
            row[x * 3 + 0] = src[x * 4 + 0];  // B
            row[x * 3 + 1] = src[x * 4 + 1];  // G
            row[x * 3 + 2] = src[x * 4 + 2];  // R
        }
        fwrite(row.data(), rowSize + pad, 1, f);
    }

    fclose(f);
    return true;
}

int wmain(int argc, wchar_t** argv) {
    int wanted = (argc > 1) ? _wtoi(argv[1]) : 0;

    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION);

    IMFAttributes* attrs = nullptr;
    MFCreateAttributes(&attrs, 1);
    attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    MFEnumDeviceSources(attrs, &devices, &count);
    attrs->Release();

    if (wanted < 0 || (UINT32)wanted >= count) {
        printf("device index out of range\n");
        return 1;
    }

    wchar_t name[512] = {};
    UINT32 nameLen = 0;
    devices[wanted]->GetString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, name, 512, &nameLen);
    wprintf(L"Capturing from [%d] %s\n", wanted, name);

    wchar_t link[1024] = {};
    UINT32 linkLen = 0;
    devices[wanted]->GetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, link, 1024, &linkLen);

    IMFAttributes* sa = nullptr;
    MFCreateAttributes(&sa, 2);
    sa->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    sa->SetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, link);

    IMFMediaSource* source = nullptr;
    MFCreateDeviceSource(sa, &source);
    sa->Release();

    IMFAttributes* ra = nullptr;
    MFCreateAttributes(&ra, 2);
    ra->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
    ra->SetUINT32(MF_READWRITE_DISABLE_CONVERTERS, FALSE);

    IMFSourceReader* reader = nullptr;
    MFCreateSourceReaderFromMediaSource(source, ra, &reader);
    ra->Release();

    DWORD stream = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;

    // Same as app: pick native mode 0, then request RGB32
    IMFMediaType* native = nullptr;
    reader->GetNativeMediaType(stream, 0, &native);
    UINT32 w = 0, h = 0;
    MFGetAttributeSize(native, MF_MT_FRAME_SIZE, &w, &h);
    reader->SetCurrentMediaType(stream, nullptr, native);

    IMFMediaType* out = nullptr;
    MFCreateMediaType(&out);
    out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    MFSetAttributeSize(out, MF_MT_FRAME_SIZE, w, h);
    HRESULT hr = reader->SetCurrentMediaType(stream, nullptr, out);
    out->Release();
    wprintf(L"RGB32 request: 0x%08X  size=%ux%u\n", hr, w, h);

    IMFMediaType* cur = nullptr;
    GUID csub = GUID_NULL;
    UINT32 cw = 0, ch = 0, stride = 0;
    reader->GetCurrentMediaType(stream, &cur);
    MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &cw, &ch);
    cur->GetGUID(MF_MT_SUBTYPE, &csub);
    cur->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride);
    cur->Release();
    wprintf(L"current: %ux%u subtype=%08X stride=%d\n", cw, ch, csub.Data1, (int)(INT32)stride);

    // Grab a few frames to let exposure settle, keep the last
    std::vector<BYTE> frame;
    for (int i = 0; i < 8; ++i) {
        DWORD si = 0, flags = 0;
        LONGLONG ts = 0;
        IMFSample* sample = nullptr;
        if (FAILED(reader->ReadSample(stream, 0, &si, &flags, &ts, &sample)) || !sample) {
            if (sample) sample->Release();
            continue;
        }
        IMFMediaBuffer* buf = nullptr;
        sample->GetBufferByIndex(0, &buf);
        if (buf) {
            BYTE* p = nullptr;
            DWORD maxLen = 0, curLen = 0;
            if (SUCCEEDED(buf->Lock(&p, &maxLen, &curLen)) && p && curLen) {
                frame.assign(p, p + curLen);
                buf->Unlock();
            }
            buf->Release();
        }
        sample->Release();
    }

    if (frame.size() >= (size_t)cw * ch * 4) {
        if (SaveBmp(L"frame.bmp", frame.data(), (int)cw, (int)ch)) {
            printf("wrote frame.bmp (%ux%u)\n", cw, ch);
        }
    } else {
        printf("not enough data: %zu bytes for %ux%u RGB32\n", frame.size(), cw, ch);
    }

    reader->Release();
    source->Shutdown();
    source->Release();
    CoTaskMemFree(devices);
    MFShutdown();
    CoUninitialize();
    return 0;
}
