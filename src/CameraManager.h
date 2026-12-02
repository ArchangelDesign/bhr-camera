#pragma once

#include <vector>
#include <string>
#include <map>
#include <utility>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wx/wx.h>

// A capture mode reported by the device driver.
struct VideoMode {
    int width = 0;
    int height = 0;
    int fpsNumerator = 0;
    int fpsDenominator = 1;
    GUID subtype = GUID_NULL;

    int Fps() const {
        return fpsDenominator > 0
            ? (int)((fpsNumerator + fpsDenominator / 2) / fpsDenominator)
            : 0;
    }
};

struct CameraInfo {
    std::wstring name;
    std::wstring deviceId;
};

class CameraManager {
public:
    CameraManager();
    ~CameraManager();

    // List all available cameras
    std::vector<CameraInfo> EnumerateCameras();

    // Capture modes actually supported by the given device
    std::vector<VideoMode> GetVideoModes(const std::wstring& deviceId);
    std::vector<std::pair<int, int>> GetSupportedResolutions(const std::wstring& deviceId);
    std::vector<int> GetSupportedFramerates(const std::wstring& deviceId, int width, int height);

    // Initialize and start streaming from first camera, using its best mode
    bool InitializeFirstCamera();

    // Initialize and start streaming from specific camera and mode
    bool InitializeCamera(const std::wstring& deviceId, int width, int height, int framerate);

    // Stop streaming
    void Stop();

    std::wstring GetCurrentDeviceId() const { return currentDeviceId; }
    int GetCurrentWidth() const { return currentWidth; }
    int GetCurrentHeight() const { return currentHeight; }
    int GetCurrentFramerate() const { return currentFps; }

    // Reason for the most recent initialization/enumeration failure
    const std::wstring& GetLastError() const { return lastError; }

    // Get current frame as wxBitmap for display
    wxBitmap GetCurrentFrame();

private:
    // A native media type together with the index it was reported at
    struct NativeMode {
        DWORD index = 0;
        VideoMode mode;
    };

    IMFMediaSource* mediaSource = nullptr;
    IMFSourceReader* sourceReader = nullptr;

    std::wstring currentDeviceId;
    int currentWidth = 0;
    int currentHeight = 0;
    int currentStride = 0;
    int currentFps = 0;
    GUID currentSubtype = GUID_NULL;

    wxBitmap lastFrame;

    std::map<std::wstring, std::vector<VideoMode>> modeCache;
    std::wstring lastError;

    bool InitializeMediaFoundation();
    IMFSourceReader* CreateReaderForDevice(const std::wstring& deviceId, IMFMediaSource** source);
    std::vector<NativeMode> ReadNativeModes(IMFSourceReader* reader);
    void UpdateCurrentMediaTypeInfo();

    bool CaptureFrame();
    wxBitmap ConvertSampleToWxBitmap(IMFSample* sample);
    wxBitmap ConvertRGB32ToWxBitmap(const BYTE* data, size_t length, int width, int height, int stride);
    wxBitmap ConvertRGB24ToWxBitmap(const BYTE* data, size_t length, int width, int height, int stride);
    wxBitmap ConvertNV12ToWxBitmap(const BYTE* data, size_t length, int width, int height, int stride);
    wxBitmap ConvertYUY2ToWxBitmap(const BYTE* data, size_t length, int width, int height, int stride);
    wxBitmap ConvertUYVYToWxBitmap(const BYTE* data, size_t length, int width, int height, int stride);
    wxBitmap DecodeMJPGToWxBitmap(const BYTE* data, size_t length);

    static int DefaultStride(REFGUID subtype, int width);
};
