// Temporary diagnostic: compares RGB32 output vs native decode to determine orientation.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mfobjects.h>
#include <stdio.h>
#include <vector>
#include <cmath>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")

struct Gray {
    int w = 0, h = 0;
    std::vector<unsigned char> p;
};

static Gray DecodeYUY2(const BYTE* d, int w, int h, int stride) {
    Gray g; g.w = w; g.h = h; g.p.resize((size_t)w * h);
    for (int y = 0; y < h; ++y) {
        const BYTE* row = d + (size_t)y * stride;
        for (int x = 0; x < w; ++x) {
            int Y = row[x * 2];
            int U = (x % 2 == 0) ? row[x * 2 + 1] : row[x * 2 - 1];
            int V = (x % 2 == 0) ? row[x * 2 + 3] : row[x * 2 + 1];
            int C = Y - 16, D = U - 128, E = V - 128;
            int R = (298 * C + 409 * E + 128) >> 8;
            int G = (298 * C - 100 * D - 208 * E + 128) >> 8;
            int B = (298 * C + 516 * D + 128) >> 8;
            R = R < 0 ? 0 : R > 255 ? 255 : R;
            G = G < 0 ? 0 : G > 255 ? 255 : G;
            B = B < 0 ? 0 : B > 255 ? 255 : B;
            g.p[(size_t)y * w + x] = (unsigned char)((R * 77 + G * 150 + B * 29) >> 8);
        }
    }
    return g;
}

static Gray DecodeNV12(const BYTE* d, int w, int h, int stride) {
    Gray g; g.w = w; g.h = h; g.p.resize((size_t)w * h);
    const BYTE* uvPlane = d + (size_t)stride * h;
    for (int y = 0; y < h; ++y) {
        const BYTE* yrow = d + (size_t)y * stride;
        const BYTE* uvrow = uvPlane + (size_t)(y / 2) * stride;
        for (int x = 0; x < w; ++x) {
            int Y = yrow[x];
            int U = uvrow[(x / 2) * 2];
            int V = uvrow[(x / 2) * 2 + 1];
            int C = Y - 16, D = U - 128, E = V - 128;
            int R = (298 * C + 409 * E + 128) >> 8;
            int G = (298 * C - 100 * D - 208 * E + 128) >> 8;
            int B = (298 * C + 516 * D + 128) >> 8;
            R = R < 0 ? 0 : R > 255 ? 255 : R;
            G = G < 0 ? 0 : G > 255 ? 255 : G;
            B = B < 0 ? 0 : B > 255 ? 255 : B;
            g.p[(size_t)y * w + x] = (unsigned char)((R * 77 + G * 150 + B * 29) >> 8);
        }
    }
    return g;
}

static Gray DecodeRGB32(const BYTE* d, int w, int h, int stride, bool bottomUp) {
    Gray g; g.w = w; g.h = h; g.p.resize((size_t)w * h);
    int absStride = stride < 0 ? -stride : stride;
    for (int y = 0; y < h; ++y) {
        int srcY = bottomUp ? (h - 1 - y) : y;
        const BYTE* row = d + (size_t)srcY * absStride;
        for (int x = 0; x < w; ++x) {
            const BYTE* px = row + (size_t)x * 4;
            int B = px[0], G = px[1], R = px[2];
            g.p[(size_t)y * w + x] = (unsigned char)((R * 77 + G * 150 + B * 29) >> 8);
        }
    }
    return g;
}

// mean abs diff between two grayscale images, sampled sparsely
static double Diff(const Gray& a, const Gray& b) {
    if (a.w != b.w || a.h != b.h) return 1e9;
    double sum = 0; long n = 0;
    for (int y = 0; y < a.h; y += 4) {
        for (int x = 0; x < a.w; x += 4) {
            sum += std::abs((int)a.p[(size_t)y * a.w + x] - (int)b.p[(size_t)y * a.w + x]);
            ++n;
        }
    }
    return n ? sum / n : 1e9;
}

static bool ReadOne(IMFSourceReader* reader, std::vector<BYTE>& out, GUID& sub, int& stride) {
    out.clear();
    for (int attempt = 0; attempt < 30; ++attempt) {
        DWORD si = 0, flags = 0;
        LONGLONG ts = 0;
        IMFSample* sample = nullptr;
        HRESULT hr = reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &si, &flags, &ts, &sample);
        if (FAILED(hr)) return false;
        if (!sample) continue;

        IMFMediaType* cur = nullptr;
        UINT32 w = 0, h = 0;
        if (SUCCEEDED(reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur)) && cur) {
            MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &w, &h);
            cur->GetGUID(MF_MT_SUBTYPE, &sub);
            UINT32 st = 0;
            stride = SUCCEEDED(cur->GetUINT32(MF_MT_DEFAULT_STRIDE, &st)) ? (int)(INT32)st : 0;
            cur->Release();
        }

        IMFMediaBuffer* buf = nullptr;
        if (SUCCEEDED(sample->GetBufferByIndex(0, &buf)) && buf) {
            BYTE* p = nullptr;
            DWORD maxLen = 0, curLen = 0;
            if (SUCCEEDED(buf->Lock(&p, &maxLen, &curLen)) && p && curLen) {
                out.assign(p, p + curLen);
                buf->Unlock();
            }
            buf->Release();
        }
        sample->Release();
        if (!out.empty()) return true;
    }
    return false;
}

int wmain() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION);

    IMFAttributes* attrs = nullptr;
    MFCreateAttributes(&attrs, 1);
    attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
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
        sa->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        sa->SetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, link);
        IMFMediaSource* source = nullptr;
        HRESULT hr = MFCreateDeviceSource(sa, &source);
        sa->Release();
        if (FAILED(hr) || !source) { printf("    open failed\n\n"); devices[i]->Release(); continue; }

        IMFAttributes* ra = nullptr;
        MFCreateAttributes(&ra, 2);
        ra->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
        ra->SetUINT32(MF_READWRITE_DISABLE_CONVERTERS, FALSE);
        IMFSourceReader* reader = nullptr;
        hr = MFCreateSourceReaderFromMediaSource(source, ra, &reader);
        ra->Release();
        if (FAILED(hr) || !reader) { printf("    reader failed\n\n"); source->Shutdown(); source->Release(); devices[i]->Release(); continue; }

        DWORD stream = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;

        IMFMediaType* native = nullptr;
        reader->GetNativeMediaType(stream, 0, &native);
        UINT32 w = 0, h = 0;
        GUID nsub = GUID_NULL;
        MFGetAttributeSize(native, MF_MT_FRAME_SIZE, &w, &h);
        native->GetGUID(MF_MT_SUBTYPE, &nsub);
        reader->SetCurrentMediaType(stream, nullptr, native);

        std::vector<BYTE> nativeData;
        GUID gotSub = GUID_NULL;
        int gotStride = 0;
        bool okN = ReadOne(reader, nativeData, gotSub, gotStride);
        int nstride = gotStride ? (gotStride < 0 ? -gotStride : gotStride) : (int)w;
        if (gotStride == 0 && IsEqualGUID(nsub, MFVideoFormat_YUY2)) nstride = (int)w * 2;
        wprintf(L"    native read: %s  %ux%u stride=%d len=%zu\n", okN ? L"OK" : L"FAIL", w, h, gotStride, nativeData.size());

        Gray nativeGray;
        if (okN) {
            if (IsEqualGUID(nsub, MFVideoFormat_NV12)) {
                size_t need = (size_t)nstride * h * 3 / 2;
                if (nativeData.size() >= need) nativeGray = DecodeNV12(nativeData.data(), w, h, nstride);
            } else if (IsEqualGUID(nsub, MFVideoFormat_YUY2)) {
                size_t need = (size_t)nstride * h;
                if (nativeData.size() >= need) nativeGray = DecodeYUY2(nativeData.data(), w, h, nstride);
            }
        }

        // Switch to RGB32 output
        IMFMediaType* out = nullptr;
        MFCreateMediaType(&out);
        out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        MFSetAttributeSize(out, MF_MT_FRAME_SIZE, w, h);
        hr = reader->SetCurrentMediaType(stream, nullptr, out);
        out->Release();
        wprintf(L"    set RGB32: 0x%08X\n", hr);

        std::vector<BYTE> rgbData;
        GUID rsub = GUID_NULL;
        int rstride = 0;
        bool okR = ReadOne(reader, rgbData, rsub, rstride);
        wprintf(L"    rgb read: %s stride=%d len=%zu\n", okR ? L"OK" : L"FAIL", rstride, rgbData.size());

        if (okN && okR) {
            int absStride = rstride ? (rstride < 0 ? -rstride : rstride) : (int)w * 4;
            Gray topDown = DecodeRGB32(rgbData.data(), w, h, absStride, false);
            Gray bottomUp = DecodeRGB32(rgbData.data(), w, h, absStride, true);
            printf("    diff topDown=%.2f  bottomUp=%.2f  -> %s\n",
                   Diff(nativeGray, topDown), Diff(nativeGray, bottomUp),
                   Diff(nativeGray, topDown) <= Diff(nativeGray, bottomUp) ? "TOP-DOWN" : "BOTTOM-UP");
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
