#pragma once

#include <wx/dialog.h>

class wxStaticText;
class wxButton;
class wxChoice;
class wxCheckBox;

// File > Test first-time setup: creates, resets and starts the setup sandbox (Cafe/SetupSandbox.h), a copy of mlc01
// that first-time setup can change without touching the real mlc01
class SetupSandboxDialog : public wxDialog
{
public:
	SetupSandboxDialog(wxWindow* parent);

private:
	void UpdateState();
	void OnCreate(wxCommandEvent& event);
	void OnStart(wxCommandEvent& event);
	void OnReset(wxCommandEvent& event);
	void OnReturn(wxCommandEvent& event);
	void OnDelete(wxCommandEvent& event);
	void OnOpenFolder(wxCommandEvent& event);

	// starts a new Cemu (on mlc, or the normal mlc01 if empty) and closes this one
	bool RestartCemu(const fs::path& mlc);

	wxStaticText* m_status;
	wxButton* m_create;
	wxButton* m_start;
	wxButton* m_reset;
	wxButton* m_return;
	wxButton* m_delete;
	wxChoice* m_initialLaunch;
	wxCheckBox* m_restoreSnapshot;
};
