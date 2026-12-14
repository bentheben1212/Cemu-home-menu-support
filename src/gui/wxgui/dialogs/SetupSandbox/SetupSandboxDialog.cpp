#include "wxgui/dialogs/SetupSandbox/SetupSandboxDialog.h"
#include "wxgui/MainWindow.h"
#include "wxgui/wxHelper.h"
#include "wxgui/helpers/wxHelpers.h"
#include "Cafe/SetupSandbox.h"
#include "config/ActiveSettings.h"

#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/choice.h>
#include <wx/checkbox.h>
#include <wx/button.h>
#include <wx/msgdlg.h>
#include <wx/progdlg.h>
#include <wx/stdpaths.h>
#include <wx/utils.h>

// cafe.initial_launch values offered by "Reset to first-time setup"
static const uint32 s_initialLaunchValues[] = { 255, 0, 1, 2 };

SetupSandboxDialog::SetupSandboxDialog(wxWindow* parent)
	: wxDialog(parent, wxID_ANY, _("Test first-time setup"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE)
{
	auto* sizer = new wxBoxSizer(wxVERTICAL);

	auto* intro = new wxStaticText(this, wxID_ANY,
		_("First-time setup runs on a copy of mlc01 (the setup sandbox), never on your real mlc01.\n"
		  "The copy holds sys/ (system titles, sys/config) and the system saves with the accounts. Games and their saves are not copied.\n"
		  "While Cemu runs on the sandbox, writes outside it are refused."));
	sizer->Add(intro, 0, wxALL, 10);

	m_status = new wxStaticText(this, wxID_ANY, wxEmptyString);
	sizer->Add(m_status, 0, wxLEFT | wxRIGHT | wxBOTTOM | wxEXPAND, 10);

	auto* buttons = new wxBoxSizer(wxHORIZONTAL);
	m_create = new wxButton(this, wxID_ANY, _("Create from my mlc01"));
	m_start = new wxButton(this, wxID_ANY, _("Start setup"));
	m_return = new wxButton(this, wxID_ANY, _("Return to my mlc01"));
	m_delete = new wxButton(this, wxID_ANY, _("Delete sandbox"));
	auto* openFolder = new wxButton(this, wxID_ANY, _("Open folder"));
	for (wxButton* b : { m_create, m_start, m_return, m_delete, openFolder })
		buttons->Add(b, 0, wxRIGHT, 5);
	sizer->Add(buttons, 0, wxLEFT | wxRIGHT | wxBOTTOM, 10);

	auto* resetSizer = new wxBoxSizer(wxHORIZONTAL);
	resetSizer->Add(new wxStaticText(this, wxID_ANY, _("cafe.initial_launch:")), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 5);
	m_initialLaunch = new wxChoice(this, wxID_ANY);
	m_initialLaunch->Append(_("255 (format pending, keeps accounts)"));
	m_initialLaunch->Append(_("0 (initial setup, no accounts)"));
	m_initialLaunch->Append(_("1 (account setup, no accounts)"));
	m_initialLaunch->Append(_("2 (normal boot)"));
	m_initialLaunch->SetSelection(0);
	resetSizer->Add(m_initialLaunch, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 5);
	m_reset = new wxButton(this, wxID_ANY, _("Reset to first-time setup"));
	resetSizer->Add(m_reset, 0, wxALIGN_CENTER_VERTICAL);
	sizer->Add(resetSizer, 0, wxLEFT | wxRIGHT | wxBOTTOM, 10);

	m_restoreSnapshot = new wxCheckBox(this, wxID_ANY, _("Restore sys/config, accounts and saves to the copied state first"));
	m_restoreSnapshot->SetValue(true);
	sizer->Add(m_restoreSnapshot, 0, wxLEFT | wxRIGHT | wxBOTTOM, 10);

	sizer->Add(CreateButtonSizer(wxCLOSE), 0, wxALL | wxALIGN_RIGHT, 10);
	SetEscapeId(wxID_CLOSE);

	m_create->Bind(wxEVT_BUTTON, &SetupSandboxDialog::OnCreate, this);
	m_start->Bind(wxEVT_BUTTON, &SetupSandboxDialog::OnStart, this);
	m_reset->Bind(wxEVT_BUTTON, &SetupSandboxDialog::OnReset, this);
	m_return->Bind(wxEVT_BUTTON, &SetupSandboxDialog::OnReturn, this);
	m_delete->Bind(wxEVT_BUTTON, &SetupSandboxDialog::OnDelete, this);
	openFolder->Bind(wxEVT_BUTTON, &SetupSandboxDialog::OnOpenFolder, this);

	SetSizerAndFit(sizer);
	UpdateState();
	CentreOnParent();
}

void SetupSandboxDialog::UpdateState()
{
	const bool active = SetupSandbox::IsActive();
	const bool exists = SetupSandbox::Exists();
	std::string status;
	if (active)
		status = fmt::format("Cemu is running on the setup sandbox.\nSandbox: {}\nCopied from: {}", _pathToUtf8(SetupSandbox::GetMlcPath()), _pathToUtf8(SetupSandbox::GetSourcePath()));
	else if (exists)
		status = fmt::format("Sandbox: {}\nCopied from: {}", _pathToUtf8(SetupSandbox::GetMlcPath()), _pathToUtf8(SetupSandbox::GetSourcePath()));
	else
		status = fmt::format("No sandbox yet. It will be created in {}", _pathToUtf8(SetupSandbox::GetRoot()));
	if (exists)
	{
		auto v = SetupSandbox::GetInitialLaunch();
		status += v ? fmt::format("\nSandbox cafe.initial_launch: {}", *v) : "\nSandbox cafe.initial_launch: not set";
	}
	m_status->SetLabel(wxString::FromUTF8(status));
	m_create->Enable(!active);
	m_create->SetLabel(exists ? _("Refresh from my mlc01") : _("Create from my mlc01"));
	m_start->Enable(exists);
	m_start->SetLabel(active ? _("Launch Cafe OS") : _("Start setup"));
	m_return->Enable(active);
	m_delete->Enable(exists && !active);
	m_reset->Enable(exists);
	m_initialLaunch->Enable(exists);
	m_restoreSnapshot->Enable(exists);
	Layout();
	Fit();
}

void SetupSandboxDialog::OnCreate(wxCommandEvent& event)
{
	const fs::path realMlc = ActiveSettings::GetMlcPath();
	SetupSandbox::CopyEstimate estimate = SetupSandbox::EstimateCopy(realMlc);
	wxString question = formatWxString(_("Copy sys/ and the system saves (with the accounts) of\n{}\ninto the setup sandbox?\n\n{} files, {} MB. Your mlc01 is only read.{}"),
		_pathToUtf8(realMlc), estimate.files, estimate.bytes / (1024 * 1024),
		SetupSandbox::Exists() ? "\n\nThe current sandbox is replaced." : "");
	if (wxMessageBox(question, _("Test first-time setup"), wxYES_NO | wxICON_QUESTION, this) != wxYES)
		return;
	wxProgressDialog progressDialog(_("Test first-time setup"), _("Copying into the setup sandbox..."), 1000, this,
		wxPD_APP_MODAL | wxPD_CAN_ABORT | wxPD_AUTO_HIDE | wxPD_ELAPSED_TIME | wxPD_REMAINING_TIME);
	std::string error;
	bool ok = SetupSandbox::Create(realMlc, [&](uint64 done, uint64 total) {
		int value = total ? (int)std::min<uint64>(999, done * 1000 / total) : 0;
		return progressDialog.Update(value);
	}, error);
	progressDialog.Update(1000);
	if (!ok)
		wxMessageBox(wxString::FromUTF8(error), _("Test first-time setup"), wxOK | wxICON_ERROR, this);
	UpdateState();
}

void SetupSandboxDialog::OnStart(wxCommandEvent& event)
{
	if (SetupSandbox::IsActive())
	{
		EndModal(wxID_OK);
		MainWindow::RequestLaunchCafeOS();
		return;
	}
	if (wxMessageBox(_("Cemu restarts on the setup sandbox and launches Cafe OS. Continue?"), _("Test first-time setup"), wxYES_NO | wxICON_QUESTION, this) != wxYES)
		return;
	SetupSandbox::SetAutostart();
	RestartCemu(SetupSandbox::GetMlcPath());
}

void SetupSandboxDialog::OnReset(wxCommandEvent& event)
{
	int sel = m_initialLaunch->GetSelection();
	if (sel < 0 || sel >= (int)std::size(s_initialLaunchValues))
		return;
	std::string error;
	if (!SetupSandbox::Reset(s_initialLaunchValues[sel], m_restoreSnapshot->GetValue(), error))
		wxMessageBox(wxString::FromUTF8(error), _("Test first-time setup"), wxOK | wxICON_ERROR, this);
	UpdateState();
}

void SetupSandboxDialog::OnReturn(wxCommandEvent& event)
{
	RestartCemu({});
}

void SetupSandboxDialog::OnDelete(wxCommandEvent& event)
{
	if (wxMessageBox(formatWxString(_("Delete the setup sandbox in\n{}?"), _pathToUtf8(SetupSandbox::GetRoot())), _("Test first-time setup"), wxYES_NO | wxICON_WARNING, this) != wxYES)
		return;
	std::string error;
	if (!SetupSandbox::Delete(error))
		wxMessageBox(wxString::FromUTF8(error), _("Test first-time setup"), wxOK | wxICON_ERROR, this);
	UpdateState();
}

void SetupSandboxDialog::OnOpenFolder(wxCommandEvent& event)
{
	std::error_code ec;
	fs::create_directories(SetupSandbox::GetRoot(), ec);
	wxLaunchDefaultApplication(wxHelper::FromPath(SetupSandbox::GetRoot()));
}

bool SetupSandboxDialog::RestartCemu(const fs::path& mlc)
{
	std::string exe;
	if (const char* appImage = getenv("APPIMAGE"); appImage && *appImage)
		exe = appImage; // the AppImage itself: the running binary's path disappears once this process exits
	else
		exe = wxStandardPaths::Get().GetExecutablePath().utf8_string();
	std::vector<std::string> args;
#if BOOST_OS_WINDOWS
	args.emplace_back(exe);
#else
	// start the new Cemu a moment after this one has exited and saved its settings
	args.emplace_back("/bin/sh");
	args.emplace_back("-c");
	args.emplace_back("sleep 2; exec \"$0\" \"$@\"");
	args.emplace_back(exe);
#endif
	if (!mlc.empty())
	{
		args.emplace_back("--mlc");
		args.emplace_back(_pathToUtf8(mlc));
	}
	std::vector<const char*> argv;
	for (auto& a : args)
		argv.emplace_back(a.c_str());
	argv.emplace_back(nullptr);
	cemuLog_log(LogType::Force, "SETUP SANDBOX: restarting Cemu{}", mlc.empty() ? " on the normal mlc01" : fmt::format(" with --mlc {}", _pathToUtf8(mlc)));
	if (wxExecute(argv.data(), wxEXEC_ASYNC) <= 0)
	{
		wxMessageBox(formatWxString(_("Couldn't restart Cemu ({}). Start it yourself{}."), exe, mlc.empty() ? std::string() : fmt::format(" with --mlc \"{}\"", _pathToUtf8(mlc))),
			_("Test first-time setup"), wxOK | wxICON_ERROR, this);
		return false;
	}
	EndModal(wxID_OK);
	if (g_mainFrame)
		g_mainFrame->Close(true);
	return true;
}
