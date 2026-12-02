#include "SettingsDialog.h"
#include "CameraManager.h"
#include "MainFrame.h"

#include <algorithm>

wxBEGIN_EVENT_TABLE(SettingsDialog, wxDialog)
wxEND_EVENT_TABLE()

SettingsDialog::SettingsDialog(wxWindow* parent, CameraManager* cameraManager)
    : wxDialog(parent, wxID_ANY, "BHR Camera Settings", wxDefaultPosition, wxSize(460, 320),
               wxDEFAULT_DIALOG_STYLE),
      cameraManager(cameraManager),
      mainFrame(dynamic_cast<MainFrame*>(parent)) {

    wxBoxSizer* sizer = new wxBoxSizer(wxVERTICAL);

    // Camera selection
    wxBoxSizer* cameraSizer = new wxBoxSizer(wxHORIZONTAL);
    cameraSizer->Add(new wxStaticText(this, wxID_ANY, "Camera:"), 0,
                     wxALL | wxALIGN_CENTER_VERTICAL, 5);
    cameraChoice = new wxComboBox(this, wxID_ANY, "", wxDefaultPosition,
                                  wxSize(300, -1), 0, nullptr, wxCB_READONLY);
    cameraChoice->Bind(wxEVT_COMBOBOX, &SettingsDialog::OnCameraChanged, this);
    cameraSizer->Add(cameraChoice, 1, wxALL, 5);
    sizer->Add(cameraSizer, 0, wxEXPAND | wxALL, 5);

    // Resolution selection
    wxBoxSizer* resSizer = new wxBoxSizer(wxHORIZONTAL);
    resSizer->Add(new wxStaticText(this, wxID_ANY, "Resolution:"), 0,
                  wxALL | wxALIGN_CENTER_VERTICAL, 5);
    resolutionChoice = new wxComboBox(this, wxID_ANY, "", wxDefaultPosition,
                                      wxSize(300, -1), 0, nullptr, wxCB_READONLY);
    resolutionChoice->Bind(wxEVT_COMBOBOX, &SettingsDialog::OnResolutionChanged, this);
    resSizer->Add(resolutionChoice, 1, wxALL, 5);
    sizer->Add(resSizer, 0, wxEXPAND | wxALL, 5);

    // Framerate selection
    wxBoxSizer* fpsSizer = new wxBoxSizer(wxHORIZONTAL);
    fpsSizer->Add(new wxStaticText(this, wxID_ANY, "Framerate:"), 0,
                  wxALL | wxALIGN_CENTER_VERTICAL, 5);
    framerateChoice = new wxComboBox(this, wxID_ANY, "", wxDefaultPosition,
                                     wxSize(300, -1), 0, nullptr, wxCB_READONLY);
    framerateChoice->Bind(wxEVT_COMBOBOX, &SettingsDialog::OnFramerateChanged, this);
    fpsSizer->Add(framerateChoice, 1, wxALL, 5);
    sizer->Add(fpsSizer, 0, wxEXPAND | wxALL, 5);

    // Keep aspect ratio checkbox
    keepAspectRatioCheckbox = new wxCheckBox(this, wxID_ANY, "Keep aspect ratio");
    keepAspectRatioCheckbox->SetValue(mainFrame ? mainFrame->GetKeepAspectRatio() : true);
    sizer->Add(keepAspectRatioCheckbox, 0, wxALL, 10);

    // Camera settings button
    wxButton* cameraSettingsBtn = new wxButton(this, wxID_ANY, "Camera Settings...");
    cameraSettingsBtn->Bind(wxEVT_BUTTON, &SettingsDialog::OnCameraSettings, this);
    sizer->Add(cameraSettingsBtn, 0, wxEXPAND | wxALL, 5);

    // OK/Cancel buttons
    wxBoxSizer* buttonSizer = new wxBoxSizer(wxHORIZONTAL);
    wxButton* okBtn = new wxButton(this, wxID_OK, "OK");
    wxButton* cancelBtn = new wxButton(this, wxID_CANCEL, "Cancel");
    okBtn->Bind(wxEVT_BUTTON, &SettingsDialog::OnOK, this);
    buttonSizer->Add(okBtn, 0, wxALL, 5);
    buttonSizer->Add(cancelBtn, 0, wxALL, 5);
    sizer->Add(buttonSizer, 0, wxALIGN_RIGHT | wxALL, 5);

    SetSizer(sizer);

    PopulateCameras();
    PopulateResolutions();
    PopulateFramerates();
}

std::wstring SettingsDialog::GetSelectedDeviceId() const {
    int index = cameraChoice->GetSelection();
    if (index == wxNOT_FOUND || index < 0 || (size_t)index >= cameraIds.size()) {
        return std::wstring();
    }
    return cameraIds[index];
}

void SettingsDialog::PopulateCameras() {
    cameraChoice->Clear();
    cameraIds.clear();

    auto cameras = cameraManager->EnumerateCameras();
    std::wstring currentId = cameraManager->GetCurrentDeviceId();

    int selection = wxNOT_FOUND;
    for (size_t i = 0; i < cameras.size(); ++i) {
        cameraChoice->Append(cameras[i].name);
        cameraIds.push_back(cameras[i].deviceId);
        if (!currentId.empty() && cameras[i].deviceId == currentId) {
            selection = (int)i;
        }
    }

    if (selection == wxNOT_FOUND && !cameraIds.empty()) {
        selection = 0;
    }
    if (selection != wxNOT_FOUND) {
        cameraChoice->SetSelection(selection);
    }
}

void SettingsDialog::PopulateResolutions() {
    resolutionChoice->Clear();
    resolutions.clear();

    std::wstring deviceId = GetSelectedDeviceId();
    if (deviceId.empty()) {
        return;
    }

    int selection = wxNOT_FOUND;
    int currentWidth = 0, currentHeight = 0;
    if (deviceId == cameraManager->GetCurrentDeviceId()) {
        currentWidth = cameraManager->GetCurrentWidth();
        currentHeight = cameraManager->GetCurrentHeight();
    }

    resolutions = cameraManager->GetSupportedResolutions(deviceId);
    if (resolutions.empty()) {
        resolutionChoice->Append("No modes reported by camera");
        resolutionChoice->SetSelection(0);
        return;
    }

    for (size_t i = 0; i < resolutions.size(); ++i) {
        resolutionChoice->Append(wxString::Format("%d x %d", resolutions[i].first,
                                                  resolutions[i].second));
        if (resolutions[i].first == currentWidth && resolutions[i].second == currentHeight) {
            selection = (int)i;
        }
    }

    if (selection == wxNOT_FOUND && !resolutions.empty()) {
        selection = 0;
    }
    if (selection != wxNOT_FOUND) {
        resolutionChoice->SetSelection(selection);
    }
}

void SettingsDialog::PopulateFramerates() {
    framerateChoice->Clear();
    framerates.clear();

    std::wstring deviceId = GetSelectedDeviceId();
    if (deviceId.empty()) {
        return;
    }

    int width = 0, height = 0;
    int resIndex = resolutionChoice->GetSelection();
    if (resIndex != wxNOT_FOUND && (size_t)resIndex < resolutions.size()) {
        width = resolutions[resIndex].first;
        height = resolutions[resIndex].second;
    }

    framerates = cameraManager->GetSupportedFramerates(deviceId, width, height);
    if (framerates.empty()) {
        framerateChoice->Append("No framerates reported");
        framerateChoice->SetSelection(0);
        return;
    }

    for (int fps : framerates) {
        framerateChoice->Append(wxString::Format("%d fps", fps));
    }

    if (!framerates.empty()) {
        int selection = 0;
        if (deviceId == cameraManager->GetCurrentDeviceId()) {
            int currentFps = cameraManager->GetCurrentFramerate();
            auto it = std::find(framerates.begin(), framerates.end(), currentFps);
            if (it != framerates.end()) {
                selection = (int)(it - framerates.begin());
            }
        }
        framerateChoice->SetSelection(selection);
    }
}

void SettingsDialog::OnCameraChanged(wxCommandEvent& event) {
    PopulateResolutions();
    PopulateFramerates();
    event.Skip();
}

void SettingsDialog::OnResolutionChanged(wxCommandEvent& event) {
    PopulateFramerates();
    event.Skip();
}

void SettingsDialog::OnFramerateChanged(wxCommandEvent& event) {
    event.Skip();
}

void SettingsDialog::OnCameraSettings(wxCommandEvent& event) {
    wxMessageBox("Camera settings dialog not yet implemented.\n"
                 "This will open the camera driver's settings dialog.",
                 "Camera Settings", wxOK | wxICON_INFORMATION, this);
    event.Skip();
}

void SettingsDialog::OnOK(wxCommandEvent& event) {
    if (mainFrame) {
        mainFrame->SetKeepAspectRatio(keepAspectRatioCheckbox->GetValue());
    }

    std::wstring deviceId = GetSelectedDeviceId();
    int resIndex = resolutionChoice->GetSelection();
    int fpsIndex = framerateChoice->GetSelection();

    if (!deviceId.empty() && resIndex != wxNOT_FOUND && (size_t)resIndex < resolutions.size()) {
        int width = resolutions[resIndex].first;
        int height = resolutions[resIndex].second;
        int fps = (fpsIndex != wxNOT_FOUND && (size_t)fpsIndex < framerates.size())
                      ? framerates[fpsIndex]
                      : 0;

        bool sameMode = deviceId == cameraManager->GetCurrentDeviceId() &&
                        width == cameraManager->GetCurrentWidth() &&
                        height == cameraManager->GetCurrentHeight() &&
                        fps == cameraManager->GetCurrentFramerate();

        if (!sameMode && !cameraManager->InitializeCamera(deviceId, width, height, fps)) {
            wxMessageBox(wxString::Format("Could not switch to %d x %d at %d fps.",
                                          width, height, fps),
                         "BHR Camera", wxOK | wxICON_ERROR, this);
        }
    }

    EndModal(wxID_OK);
}
