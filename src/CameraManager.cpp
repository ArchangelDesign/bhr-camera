#include "CameraManager.h"
#include <mfobjects.h>
#include <mferror.h>
#include <wincodec.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

bool IsUncompressed(REFGUID subtype) {
    return IsEqualGUID(subtype, MFVideoFormat_NV12) ||
           IsEqualGUID(subtype, MFVideoFormat_YUY2) ||
           IsEqualGUID(subtype, MFVideoFormat_UYVY) ||
           IsEqualGUID(subtype, MFVideoFormat_RGB32) ||
           IsEqualGUID(subtype, MFVideoFormat_RGB24);
}

std::wstring HResultText(HRESULT hr) {
    wchar_t hex[16] = {};
    swprintf_s(hex, L"0x%08X", (unsigned)hr);

    std::wstring text(hex);
    wchar_t* systemText = nullptr;
    DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                      FORMAT_MESSAGE_IGNORE_INSERTS,
                                  nullptr, (DWORD)hr, 0, (LPWSTR)&systemText, 0, nullptr);
    if (length > 0 && systemText) {
        std::wstring message(systemText, length);
        while (!message.empty() &&
               (message.back() == L'\r' || message.back() == L'\n' || message.back() == L' ')) {
            message.pop_back();
        }
        if (!message.empty()) {
            text += L" - " + message;
        }
    }
    if (systemText) {
        LocalFree(systemText);
    }
    return text;
}

std::wstring DescribeFailure(const wchar_t* action, HRESULT hr) {
    std::wstring text = action ? action : L"Camera operation";
    text += L" failed (" + HResultText(hr) + L")";

    if (hr == E_ACCESSDENIED) {
        text += L". Windows may be blocking camera access for desktop apps - check "
                L"Settings > Privacy & security > Camera and enable "
                L"\"Let desktop apps access your camera\".";
    } else if (hr == HRESULT_FROM_WIN32(ERROR_BUSY) ||
               hr == HRESULT_FROM_WIN32(ERROR_GEN_FAILURE) ||
               hr == MF_E_HW_MFT_FAILED_START_STREAMING) {
        text += L". The camera may be in use by another application.";
    }
    return text;
}

int ModeScore(const VideoMode& mode, int wantWidth, int wantHeight, int wantFps) {
    if (mode.width <= 0 || mode.height <= 0) {
        return -1;
    }

    const int fps = mode.Fps();
    int score = 0;

    if (wantWidth > 0 && wantHeight > 0) {
        if (mode.width == wantWidth && mode.height == wantHeight) {
            score += 10000;
        } else {
            // Prefer the closest resolution when the exact one is unavailable
            score -= std::abs(mode.width - wantWidth) + std::abs(mode.height - wantHeight);
        }
    } else {
        // No explicit request: prefer the largest resolution, as before
        score += (int)((long long)mode.width * mode.height / 1000);
    }

    if (wantFps > 0 && fps > 0) {
        score += 1000 - std::abs(fps - wantFps) * 10;
    } else {
        score += fps;
    }

    // Uncompressed formats need less CPU than MJPG and give better quality
    if (IsUncompressed(mode.subtype)) {
        score += 500;
    }

    return score;
}

void SortModes(std::vector<VideoMode>& modes) {
    // Largest, fastest modes first
    std::stable_sort(modes.begin(), modes.end(), [](const VideoMode& a, const VideoMode& b) {
        long long areaA = (long long)a.width * a.height;
        long long areaB = (long long)b.width * b.height;
        if (areaA != areaB) return areaA > areaB;
        if (a.Fps() != b.Fps()) return a.Fps() > b.Fps();
        return IsUncompressed(a.subtype) && !IsUncompressed(b.subtype);
    });
}

// Opens a capture device by symbolic link. Activating the IMFActivate that
// MFEnumDeviceSources reported is more reliable than matching the symbolic
// link string through MFCreateDeviceSource on every driver.
IMFMediaSource* OpenDeviceSource(const std::wstring& deviceId, HRESULT* result) {
    *result = E_FAIL;

    IMFAttributes* enumAttributes = nullptr;
    HRESULT hr = MFCreateAttributes(&enumAttributes, 1);
    if (FAILED(hr) || !enumAttributes) {
        if (enumAttributes) enumAttributes->Release();
        *result = hr;
        return nullptr;
    }
    enumAttributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                            MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);

    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    hr = MFEnumDeviceSources(enumAttributes, &devices, &count);
    enumAttributes->Release();

    IMFMediaSource* source = nullptr;
    if (SUCCEEDED(hr) && devices) {
        for (UINT32 i = 0; i < count; ++i) {
            wchar_t link[1024] = {};
            UINT32 linkLength = 0;
            bool matches =
                SUCCEEDED(devices[i]->GetString(
                    MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,
                    link, 1024, &linkLength)) &&
                deviceId == link;

            if (matches) {
                hr = devices[i]->ActivateObject(IID_PPV_ARGS(&source));
            }
            devices[i]->Release();
        }
        CoTaskMemFree(devices);
    }

    if (source) {
        *result = S_OK;
        return source;
    }

    // Fallback: let Media Foundation resolve the symbolic link itself
    IMFAttributes* openAttributes = nullptr;
    if (SUCCEEDED(MFCreateAttributes(&openAttributes, 2)) && openAttributes) {
        openAttributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                                MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        openAttributes->SetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,
                                  deviceId.c_str());
        HRESULT openHr = MFCreateDeviceSource(openAttributes, &source);
        openAttributes->Release();
        if (SUCCEEDED(openHr) && source) {
            *result = S_OK;
            return source;
        }
        hr = openHr;
    }

    *result = (hr == S_OK) ? E_FAIL : hr;
    return nullptr;
}

}  // namespace

CameraManager::CameraManager() {
    if (!InitializeMediaFoundation()) {
        lastError = L"Media Foundation could not be initialized. "
                    L"The Windows Media Feature Pack may be missing.";
    }
}

CameraManager::~CameraManager() {
    Stop();
    modeCache.clear();
    MFShutdown();
}

bool CameraManager::InitializeMediaFoundation() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        return false;
    }

    hr = MFStartup(MF_VERSION);
    return SUCCEEDED(hr);
}

int CameraManager::DefaultStride(REFGUID subtype, int width) {
    if (IsEqualGUID(subtype, MFVideoFormat_RGB32) || IsEqualGUID(subtype, MFVideoFormat_ARGB32)) {
        return width * 4;
    }
    if (IsEqualGUID(subtype, MFVideoFormat_RGB24)) {
        return width * 3;
    }
    if (IsEqualGUID(subtype, MFVideoFormat_YUY2) || IsEqualGUID(subtype, MFVideoFormat_UYVY)) {
        return width * 2;
    }
    if (IsEqualGUID(subtype, MFVideoFormat_NV12) || IsEqualGUID(subtype, MFVideoFormat_YV12)) {
        return width;
    }
    return width;
}

std::vector<CameraInfo> CameraManager::EnumerateCameras() {
    std::vector<CameraInfo> cameras;

    IMFAttributes* attributes = nullptr;
    if (FAILED(MFCreateAttributes(&attributes, 1)) || !attributes) {
        lastError = L"Media Foundation could not be initialized.";
        return cameras;
    }

    HRESULT hr = attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                                     MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (FAILED(hr)) {
        attributes->Release();
        lastError = DescribeFailure(L"Setting up device enumeration", hr);
        return cameras;
    }

    IMFActivate** ppDevices = nullptr;
    UINT32 count = 0;
    hr = MFEnumDeviceSources(attributes, &ppDevices, &count);
    attributes->Release();

    if (FAILED(hr)) {
        lastError = DescribeFailure(L"Enumerating cameras", hr);
        return cameras;
    }

    if (ppDevices) {
        for (UINT32 i = 0; i < count; ++i) {
            CameraInfo info;

            wchar_t name[512] = {};
            UINT32 nameLen = 0;
            if (SUCCEEDED(ppDevices[i]->GetString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME,
                                                 name, 512, &nameLen))) {
                info.name = name;
            }

            wchar_t deviceId[1024] = {};
            UINT32 idLen = 0;
            if (SUCCEEDED(ppDevices[i]->GetString(
                    MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,
                    deviceId, 1024, &idLen))) {
                info.deviceId = deviceId;
            }

            if (!info.deviceId.empty()) {
                if (info.name.empty()) {
                    info.name = info.deviceId;
                }
                cameras.push_back(info);
            }

            ppDevices[i]->Release();
        }
        CoTaskMemFree(ppDevices);
    }

    if (cameras.empty()) {
        lastError = L"No cameras were detected.";
    } else {
        lastError.clear();
    }

    return cameras;
}

IMFSourceReader* CameraManager::CreateReaderForDevice(const std::wstring& deviceId,
                                                      IMFMediaSource** source) {
    *source = nullptr;
    if (deviceId.empty()) {
        lastError = L"No camera device selected.";
        return nullptr;
    }

    // A device that was just released can still be reported as in use for a
    // short while, so retry the open a couple of times before giving up.
    const int kOpenAttempts = 3;
    HRESULT openResult = E_FAIL;
    for (int attempt = 0; attempt < kOpenAttempts && !*source; ++attempt) {
        *source = OpenDeviceSource(deviceId, &openResult);
        if (!*source && attempt + 1 < kOpenAttempts) {
            Sleep(150);
        }
    }

    if (!*source) {
        lastError = DescribeFailure(L"Opening the camera", openResult);
        return nullptr;
    }

    IMFAttributes* readerAttributes = nullptr;
    if (SUCCEEDED(MFCreateAttributes(&readerAttributes, 2)) && readerAttributes) {
        // Lets Media Foundation insert the video processor that converts the
        // camera's native format (NV12, YUY2, MJPG...) into plain RGB32.
        readerAttributes->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
        readerAttributes->SetUINT32(MF_READWRITE_DISABLE_CONVERTERS, FALSE);
    }

    IMFSourceReader* reader = nullptr;
    HRESULT hr = MFCreateSourceReaderFromMediaSource(*source, readerAttributes, &reader);
    if (FAILED(hr) || !reader) {
        // Not every Media Foundation runtime supports advanced video
        // processing, so retry with a plain reader before giving up.
        if (reader) {
            reader->Release();
            reader = nullptr;
        }
        hr = MFCreateSourceReaderFromMediaSource(*source, nullptr, &reader);
    }
    if (readerAttributes) {
        readerAttributes->Release();
    }

    if (FAILED(hr) || !reader) {
        (*source)->Shutdown();
        (*source)->Release();
        *source = nullptr;
        lastError = DescribeFailure(L"Starting the camera reader", hr);
        return nullptr;
    }

    return reader;
}

std::vector<CameraManager::NativeMode> CameraManager::ReadNativeModes(IMFSourceReader* reader) {
    std::vector<NativeMode> modes;
    if (!reader) {
        return modes;
    }

    const DWORD stream = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;
    for (DWORD index = 0; index < 256; ++index) {
        IMFMediaType* type = nullptr;
        HRESULT hr = reader->GetNativeMediaType(stream, index, &type);
        if (FAILED(hr) || !type) {
            if (type) type->Release();
            break;
        }

        UINT32 w = 0, h = 0;
        GUID subtype = GUID_NULL;

        bool valid = SUCCEEDED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &w, &h)) &&
                     w > 0 && h > 0 &&
                     SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) &&
                     !IsEqualGUID(subtype, MFVideoFormat_H264);

        if (valid) {
            UINT32 num = 0, den = 0;
            MFGetAttributeRatio(type, MF_MT_FRAME_RATE, &num, &den);

            NativeMode native;
            native.index = index;
            native.mode.width = (int)w;
            native.mode.height = (int)h;
            native.mode.fpsNumerator = (int)num;
            native.mode.fpsDenominator = (den > 0) ? (int)den : 1;
            native.mode.subtype = subtype;

            bool duplicate = false;
            for (const auto& existing : modes) {
                if (existing.mode.width == native.mode.width &&
                    existing.mode.height == native.mode.height &&
                    existing.mode.fpsNumerator == native.mode.fpsNumerator &&
                    existing.mode.fpsDenominator == native.mode.fpsDenominator &&
                    IsEqualGUID(existing.mode.subtype, native.mode.subtype)) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate) {
                modes.push_back(native);
            }
        }

        type->Release();
    }

    return modes;
}

std::vector<VideoMode> CameraManager::GetVideoModes(const std::wstring& deviceId) {
    auto cached = modeCache.find(deviceId);
    if (cached != modeCache.end()) {
        return cached->second;
    }

    if (deviceId.empty()) {
        return {};
    }

    std::vector<VideoMode> modes;

    if (sourceReader && deviceId == currentDeviceId) {
        // The device is already open for streaming. Opening a second source
        // reader for the same camera fails on most drivers, so reuse this one.
        for (const auto& native : ReadNativeModes(sourceReader)) {
            modes.push_back(native.mode);
        }
    } else {
        // Some drivers refuse to open a second camera while one is streaming,
        // so pause the active camera while querying a different device.
        const bool resume = sourceReader != nullptr;
        const std::wstring resumeDeviceId = currentDeviceId;
        const int resumeWidth = currentWidth;
        const int resumeHeight = currentHeight;
        const int resumeFps = currentFps;

        if (resume) {
            Stop();
        }

        IMFMediaSource* source = nullptr;
        IMFSourceReader* reader = CreateReaderForDevice(deviceId, &source);
        if (reader) {
            for (const auto& native : ReadNativeModes(reader)) {
                modes.push_back(native.mode);
            }
            reader->Release();
            source->Shutdown();
            source->Release();
        }

        if (resume) {
            InitializeCamera(resumeDeviceId, resumeWidth, resumeHeight, resumeFps);
        }
    }

    if (modes.empty()) {
        // Do not cache failures; the camera may just be temporarily busy
        return modes;
    }

    SortModes(modes);
    modeCache[deviceId] = modes;
    return modes;
}

std::vector<std::pair<int, int>> CameraManager::GetSupportedResolutions(const std::wstring& deviceId) {
    std::vector<std::pair<int, int>> resolutions;
    for (const auto& mode : GetVideoModes(deviceId)) {
        std::pair<int, int> size(mode.width, mode.height);
        if (std::find(resolutions.begin(), resolutions.end(), size) == resolutions.end()) {
            resolutions.push_back(size);
        }
    }
    return resolutions;
}

std::vector<int> CameraManager::GetSupportedFramerates(const std::wstring& deviceId,
                                                      int width, int height) {
    std::vector<int> framerates;
    for (const auto& mode : GetVideoModes(deviceId)) {
        if (width > 0 && height > 0 && (mode.width != width || mode.height != height)) {
            continue;
        }
        int fps = mode.Fps();
        if (fps > 0 && std::find(framerates.begin(), framerates.end(), fps) == framerates.end()) {
            framerates.push_back(fps);
        }
    }
    std::sort(framerates.begin(), framerates.end(), std::greater<int>());
    return framerates;
}

bool CameraManager::InitializeFirstCamera() {
    auto cameras = EnumerateCameras();
    if (cameras.empty()) {
        return false;
    }

    // Fall back to the next camera if the first one cannot be opened
    std::wstring firstFailure;
    for (const auto& camera : cameras) {
        if (InitializeCamera(camera.deviceId, 0, 0, 0)) {
            return true;
        }
        if (firstFailure.empty()) {
            firstFailure = lastError;
        }
    }

    lastError = firstFailure;
    return false;
}

bool CameraManager::InitializeCamera(const std::wstring& deviceId, int width, int height,
                                     int framerate) {
    Stop();

    IMFMediaSource* source = nullptr;
    IMFSourceReader* reader = CreateReaderForDevice(deviceId, &source);
    if (!reader) {
        return false;
    }

    const DWORD stream = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;

    // Pick the native media type closest to the requested mode from the same
    // reader we will stream with, so the device is only opened once.
    std::vector<NativeMode> natives = ReadNativeModes(reader);
    if (natives.empty()) {
        lastError = L"The camera did not report any usable video modes.";
        reader->Release();
        source->Shutdown();
        source->Release();
        return false;
    }

    size_t bestIndex = 0;
    int bestScore = -1000000;
    for (size_t i = 0; i < natives.size(); ++i) {
        int score = ModeScore(natives[i].mode, width, height, framerate);
        if (score > bestScore) {
            bestScore = score;
            bestIndex = i;
        }
    }

    const VideoMode& chosen = natives[bestIndex].mode;

    IMFMediaType* nativeType = nullptr;
    HRESULT hr = reader->GetNativeMediaType(stream, natives[bestIndex].index, &nativeType);
    if (FAILED(hr) || !nativeType) {
        lastError = DescribeFailure(L"Reading the camera mode", hr);
        reader->Release();
        source->Shutdown();
        source->Release();
        return false;
    }

    hr = reader->SetCurrentMediaType(stream, nullptr, nativeType);
    if (FAILED(hr)) {
        lastError = DescribeFailure(L"Selecting the camera mode", hr);
        nativeType->Release();
        reader->Release();
        source->Shutdown();
        source->Release();
        return false;
    }

    // Ask for RGB32 so every camera ends up in one format we know how to render
    IMFMediaType* outputType = nullptr;
    if (SUCCEEDED(MFCreateMediaType(&outputType)) && outputType) {
        outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        outputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        MFSetAttributeSize(outputType, MF_MT_FRAME_SIZE, (UINT32)chosen.width, (UINT32)chosen.height);

        if (FAILED(reader->SetCurrentMediaType(stream, nullptr, outputType))) {
            // No converter available - capture the native type instead
            reader->SetCurrentMediaType(stream, nullptr, nativeType);
        }
        outputType->Release();
    }

    nativeType->Release();

    sourceReader = reader;
    mediaSource = source;
    currentDeviceId = deviceId;
    currentFps = chosen.Fps();

    UpdateCurrentMediaTypeInfo();
    if (currentWidth <= 0 || currentHeight <= 0) {
        lastError = L"The camera did not report a frame size.";
        Stop();
        return false;
    }
    return true;
}

void CameraManager::UpdateCurrentMediaTypeInfo() {
    currentWidth = 0;
    currentHeight = 0;
    currentStride = 0;
    currentSubtype = GUID_NULL;

    if (!sourceReader) {
        return;
    }

    IMFMediaType* type = nullptr;
    if (FAILED(sourceReader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &type)) ||
        !type) {
        return;
    }

    UINT32 w = 0, h = 0;
    if (SUCCEEDED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &w, &h))) {
        currentWidth = (int)w;
        currentHeight = (int)h;
    }

    type->GetGUID(MF_MT_SUBTYPE, &currentSubtype);

    UINT32 num = 0, den = 0;
    if (SUCCEEDED(MFGetAttributeRatio(type, MF_MT_FRAME_RATE, &num, &den)) && num > 0 && den > 0) {
        currentFps = (int)((num + den / 2) / den);
    }

    UINT32 stride = 0;
    if (SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride))) {
        currentStride = (int)(INT32)stride;
    }

    type->Release();
}

void CameraManager::Stop() {
    if (sourceReader) {
        sourceReader->Release();
        sourceReader = nullptr;
    }

    if (mediaSource) {
        mediaSource->Shutdown();
        mediaSource->Release();
        mediaSource = nullptr;
    }

    lastFrame = wxBitmap();
    currentWidth = 0;
    currentHeight = 0;
    currentStride = 0;
    currentSubtype = GUID_NULL;
}

wxBitmap CameraManager::GetCurrentFrame() {
    if (!sourceReader) {
        return wxBitmap();
    }

    CaptureFrame();
    return lastFrame;
}

bool CameraManager::CaptureFrame() {
    if (!sourceReader) {
        return false;
    }

    DWORD streamIndex = 0;
    DWORD flags = 0;
    LONGLONG timestamp = 0;
    IMFSample* sample = nullptr;

    HRESULT hr = sourceReader->ReadSample(
        (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM,
        0,
        &streamIndex,
        &flags,
        &timestamp,
        &sample);

    if (FAILED(hr)) {
        if (sample) sample->Release();
        return false;
    }

    if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
        UpdateCurrentMediaTypeInfo();
    }

    if ((flags & MF_SOURCE_READERF_STREAMTICK) ||
        (flags & MF_SOURCE_READERF_ENDOFSTREAM) ||
        !sample) {
        if (sample) sample->Release();
        return false;
    }

    wxBitmap frame = ConvertSampleToWxBitmap(sample);
    sample->Release();

    if (frame.IsOk()) {
        lastFrame = frame;
        return true;
    }
    return false;
}

wxBitmap CameraManager::ConvertSampleToWxBitmap(IMFSample* sample) {
    if (!sample) return wxBitmap();

    IMFMediaBuffer* buffer = nullptr;
    if (FAILED(sample->GetBufferByIndex(0, &buffer)) || !buffer) {
        return wxBitmap();
    }

    BYTE* data = nullptr;
    DWORD maxLen = 0, curLen = 0;
    if (FAILED(buffer->Lock(&data, &maxLen, &curLen)) || !data || curLen == 0) {
        buffer->Unlock();
        buffer->Release();
        return wxBitmap();
    }

    // Copy out so the buffer can be released before the (slower) conversion
    std::vector<BYTE> copy(data, data + curLen);
    buffer->Unlock();
    buffer->Release();

    int width = currentWidth;
    int height = currentHeight;
    if (width <= 0 || height <= 0) {
        return wxBitmap();
    }

    int stride = currentStride != 0 ? currentStride : DefaultStride(currentSubtype, width);

    if (IsEqualGUID(currentSubtype, MFVideoFormat_RGB32) ||
        IsEqualGUID(currentSubtype, MFVideoFormat_ARGB32)) {
        return ConvertRGB32ToWxBitmap(copy.data(), copy.size(), width, height, stride);
    }
    if (IsEqualGUID(currentSubtype, MFVideoFormat_RGB24)) {
        return ConvertRGB24ToWxBitmap(copy.data(), copy.size(), width, height, stride);
    }
    if (IsEqualGUID(currentSubtype, MFVideoFormat_NV12)) {
        return ConvertNV12ToWxBitmap(copy.data(), copy.size(), width, height, stride);
    }
    if (IsEqualGUID(currentSubtype, MFVideoFormat_YUY2)) {
        return ConvertYUY2ToWxBitmap(copy.data(), copy.size(), width, height, stride);
    }
    if (IsEqualGUID(currentSubtype, MFVideoFormat_UYVY)) {
        return ConvertUYVYToWxBitmap(copy.data(), copy.size(), width, height, stride);
    }
    if (IsEqualGUID(currentSubtype, MFVideoFormat_MJPG)) {
        return DecodeMJPGToWxBitmap(copy.data(), copy.size());
    }

    return wxBitmap();
}

namespace {

inline unsigned char Clamp8(int value) {
    return (unsigned char)(value < 0 ? 0 : (value > 255 ? 255 : value));
}

inline void YuvToRgb(int Y, int U, int V, unsigned char& r, unsigned char& g, unsigned char& b) {
    int C = Y - 16;
    int D = U - 128;
    int E = V - 128;
    r = Clamp8((298 * C + 409 * E + 128) >> 8);
    g = Clamp8((298 * C - 100 * D - 208 * E + 128) >> 8);
    b = Clamp8((298 * C + 516 * D + 128) >> 8);
}

}  // namespace

wxBitmap CameraManager::ConvertRGB32ToWxBitmap(const BYTE* data, size_t length, int width,
                                               int height, int stride) {
    int absStride = std::abs(stride);
    if (!data || width <= 0 || height <= 0 || absStride < width * 4 ||
        length < (size_t)absStride * height) {
        return wxBitmap();
    }

    bool bottomUp = stride < 0;

    wxImage image(width, height);
    unsigned char* out = image.GetData();

    for (int y = 0; y < height; ++y) {
        int srcY = bottomUp ? (height - 1 - y) : y;
        const BYTE* row = data + (size_t)srcY * absStride;
        unsigned char* dst = out + (size_t)y * width * 3;
        for (int x = 0; x < width; ++x) {
            dst[x * 3 + 0] = row[x * 4 + 2];  // R
            dst[x * 3 + 1] = row[x * 4 + 1];  // G
            dst[x * 3 + 2] = row[x * 4 + 0];  // B
        }
    }

    return wxBitmap(image);
}

wxBitmap CameraManager::ConvertRGB24ToWxBitmap(const BYTE* data, size_t length, int width,
                                               int height, int stride) {
    int absStride = std::abs(stride);
    if (!data || width <= 0 || height <= 0 || absStride < width * 3 ||
        length < (size_t)absStride * height) {
        return wxBitmap();
    }

    bool bottomUp = stride < 0;

    wxImage image(width, height);
    unsigned char* out = image.GetData();

    for (int y = 0; y < height; ++y) {
        int srcY = bottomUp ? (height - 1 - y) : y;
        const BYTE* row = data + (size_t)srcY * absStride;
        unsigned char* dst = out + (size_t)y * width * 3;
        for (int x = 0; x < width; ++x) {
            dst[x * 3 + 0] = row[x * 3 + 2];
            dst[x * 3 + 1] = row[x * 3 + 1];
            dst[x * 3 + 2] = row[x * 3 + 0];
        }
    }

    return wxBitmap(image);
}

wxBitmap CameraManager::ConvertNV12ToWxBitmap(const BYTE* data, size_t length, int width,
                                              int height, int stride) {
    int absStride = std::abs(stride);
    if (!data || width <= 0 || height <= 0 || absStride < width ||
        length < (size_t)absStride * height * 3 / 2) {
        return wxBitmap();
    }

    const BYTE* yPlane = data;
    const BYTE* uvPlane = data + (size_t)absStride * height;

    wxImage image(width, height);
    unsigned char* out = image.GetData();

    for (int y = 0; y < height; ++y) {
        const BYTE* yRow = yPlane + (size_t)y * absStride;
        const BYTE* uvRow = uvPlane + (size_t)(y / 2) * absStride;
        unsigned char* dst = out + (size_t)y * width * 3;

        for (int x = 0; x < width; ++x) {
            unsigned char r, g, b;
            YuvToRgb(yRow[x], uvRow[(x / 2) * 2], uvRow[(x / 2) * 2 + 1], r, g, b);
            dst[x * 3 + 0] = r;
            dst[x * 3 + 1] = g;
            dst[x * 3 + 2] = b;
        }
    }

    return wxBitmap(image);
}

wxBitmap CameraManager::ConvertYUY2ToWxBitmap(const BYTE* data, size_t length, int width,
                                              int height, int stride) {
    int absStride = std::abs(stride);
    if (!data || width <= 0 || height <= 0 || absStride < width * 2 ||
        length < (size_t)absStride * height) {
        return wxBitmap();
    }

    wxImage image(width, height);
    unsigned char* out = image.GetData();

    for (int y = 0; y < height; ++y) {
        const BYTE* row = data + (size_t)y * absStride;
        unsigned char* dst = out + (size_t)y * width * 3;

        for (int x = 0; x < width; x += 2) {
            int Y0 = row[0];
            int U = row[1];
            int Y1 = row[2];
            int V = row[3];
            row += 4;

            unsigned char r, g, b;
            YuvToRgb(Y0, U, V, r, g, b);
            dst[0] = r; dst[1] = g; dst[2] = b;
            dst += 3;

            if (x + 1 < width) {
                YuvToRgb(Y1, U, V, r, g, b);
                dst[0] = r; dst[1] = g; dst[2] = b;
                dst += 3;
            }
        }
    }

    return wxBitmap(image);
}

wxBitmap CameraManager::ConvertUYVYToWxBitmap(const BYTE* data, size_t length, int width,
                                              int height, int stride) {
    int absStride = std::abs(stride);
    if (!data || width <= 0 || height <= 0 || absStride < width * 2 ||
        length < (size_t)absStride * height) {
        return wxBitmap();
    }

    wxImage image(width, height);
    unsigned char* out = image.GetData();

    for (int y = 0; y < height; ++y) {
        const BYTE* row = data + (size_t)y * absStride;
        unsigned char* dst = out + (size_t)y * width * 3;

        for (int x = 0; x < width; x += 2) {
            int U = row[0];
            int Y0 = row[1];
            int V = row[2];
            int Y1 = row[3];
            row += 4;

            unsigned char r, g, b;
            YuvToRgb(Y0, U, V, r, g, b);
            dst[0] = r; dst[1] = g; dst[2] = b;
            dst += 3;

            if (x + 1 < width) {
                YuvToRgb(Y1, U, V, r, g, b);
                dst[0] = r; dst[1] = g; dst[2] = b;
                dst += 3;
            }
        }
    }

    return wxBitmap(image);
}

wxBitmap CameraManager::DecodeMJPGToWxBitmap(const BYTE* data, size_t length) {
    if (!data || length == 0) {
        return wxBitmap();
    }

    IWICImagingFactory* factory = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;
    wxBitmap result;

    do {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&factory)))) {
            break;
        }
        if (FAILED(factory->CreateStream(&stream))) break;
        if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data), (DWORD)length))) break;
        if (FAILED(factory->CreateDecoderFromStream(stream, nullptr,
                                                    WICDecodeMetadataCacheOnDemand, &decoder))) {
            break;
        }
        if (FAILED(decoder->GetFrame(0, &frame))) break;
        if (FAILED(factory->CreateFormatConverter(&converter))) break;
        if (FAILED(converter->Initialize(frame, GUID_WICPixelFormat24bppBGR,
                                         WICBitmapDitherTypeNone, nullptr, 0.0,
                                         WICBitmapPaletteTypeCustom))) {
            break;
        }

        UINT w = 0, h = 0;
        if (FAILED(converter->GetSize(&w, &h)) || w == 0 || h == 0) break;

        UINT bufferSize = w * h * 3;
        std::vector<BYTE> pixels(bufferSize);
        if (FAILED(converter->CopyPixels(nullptr, w * 3, bufferSize, pixels.data()))) break;

        wxImage image((int)w, (int)h);
        unsigned char* dst = image.GetData();
        for (size_t i = 0, count = (size_t)w * h; i < count; ++i) {
            dst[i * 3 + 0] = pixels[i * 3 + 2];
            dst[i * 3 + 1] = pixels[i * 3 + 1];
            dst[i * 3 + 2] = pixels[i * 3 + 0];
        }
        result = wxBitmap(image);
    } while (false);

    if (converter) converter->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (stream) stream->Release();
    if (factory) factory->Release();

    return result;
}
