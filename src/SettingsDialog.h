#pragma once

#include <wx/wx.h>
#include <vector>
#include <string>
#include <utility>

class CameraManager;
class MainFrame;

class SettingsDialog : public wxDialog {
public:
    SettingsDialog(wxWindow* parent, CameraManager* cameraManager);

private:
    CameraManager* cameraManager;
    MainFrame* mainFrame;
    wxComboBox* cameraChoice;
    wxComboBox* resolutionChoice;
    wxComboBox* framerateChoice;
    wxCheckBox* keepAspectRatioCheckbox;

    std::vector<std::wstring> cameraIds;
    std::vector<std::pair<int, int>> resolutions;
    std::vector<int> framerates;

    void OnCameraChanged(wxCommandEvent& event);
    void OnResolutionChanged(wxCommandEvent& event);
    void OnFramerateChanged(wxCommandEvent& event);
    void OnCameraSettings(wxCommandEvent& event);
    void OnOK(wxCommandEvent& event);

    void PopulateCameras();
    void PopulateResolutions();
    void PopulateFramerates();

    std::wstring GetSelectedDeviceId() const;

    wxDECLARE_EVENT_TABLE();
};
