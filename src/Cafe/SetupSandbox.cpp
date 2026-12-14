#include "Cafe/SetupSandbox.h"
#include "config/ActiveSettings.h"
#include "Common/FileStream.h"
#include <pugixml.hpp>
#include <boost/algorithm/string.hpp>
#include <fstream>

namespace SetupSandbox
{
	static fs::path _Canonical(const fs::path& p)
	{
		std::error_code ec;
		fs::path abs = fs::absolute(p, ec);
		if (ec)
			abs = p;
		fs::path c = fs::weakly_canonical(abs, ec);
		return (ec ? abs : c).lexically_normal();
	}

	// true if path is base or inside it (both canonical)
	static bool _IsInside(const fs::path& path, const fs::path& base)
	{
		fs::path rel = path.lexically_relative(base);
		if (rel.empty())
			return false;
		auto it = rel.begin();
		if (it == rel.end())
			return false;
		return *it != "..";
	}

	fs::path GetForkDataPath()
	{
#if BOOST_OS_WINDOWS
		if (const wchar_t* appData = _wgetenv(L"APPDATA"); appData && *appData)
			return fs::path(appData) / "Cemu-CafeOS";
		return ActiveSettings::GetUserDataPath().parent_path() / "Cemu-CafeOS";
#elif BOOST_OS_MACOS
		if (const char* home = getenv("HOME"); home && *home)
			return fs::path(home) / "Library/Application Support/Cemu-CafeOS";
		return ActiveSettings::GetUserDataPath().parent_path() / "Cemu-CafeOS";
#else
		if (const char* xdg = getenv("XDG_DATA_HOME"); xdg && *xdg && fs::path(xdg).is_absolute())
			return fs::path(xdg) / "Cemu-CafeOS";
		if (const char* home = getenv("HOME"); home && *home)
			return fs::path(home) / ".local/share/Cemu-CafeOS";
		return ActiveSettings::GetUserDataPath().parent_path() / "Cemu-CafeOS";
#endif
	}

	fs::path GetRoot()
	{
		return GetForkDataPath() / "setup-sandbox";
	}

	fs::path GetMlcPath()
	{
		return GetRoot() / "mlc01";
	}

	static fs::path GetSnapshotConfigPath()
	{
		return GetRoot() / "snapshot" / "sys" / "config";
	}

	static fs::path GetInfoPath()
	{
		return GetRoot() / "sandbox.txt";
	}

	bool Exists()
	{
		std::error_code ec;
		return fs::is_directory(GetMlcPath() / "sys", ec) && fs::exists(GetInfoPath(), ec);
	}

	fs::path GetSourcePath()
	{
		std::ifstream f(GetInfoPath());
		std::string line;
		while (std::getline(f, line))
		{
			if (boost::starts_with(line, "source="))
				return _utf8ToPath(line.substr(7));
		}
		return {};
	}

	static std::optional<bool> s_isActive;
	static fs::path s_rootCanonical;

	bool IsActive()
	{
		if (!s_isActive.has_value())
		{
			s_rootCanonical = _Canonical(GetRoot());
			fs::path mlc = _Canonical(ActiveSettings::GetMlcPath());
			s_isActive = mlc == _Canonical(GetMlcPath());
		}
		return *s_isActive;
	}

	void LogStartup()
	{
		if (!IsActive())
			return;
		cemuLog_log(LogType::Force, "SETUP SANDBOX: Cemu runs on the setup sandbox {}", _pathToUtf8(GetMlcPath()));
		cemuLog_log(LogType::Force, "SETUP SANDBOX: copied from {}; writes outside {} are refused", _pathToUtf8(GetSourcePath()), _pathToUtf8(GetRoot()));
		if (auto v = GetInitialLaunch())
			cemuLog_log(LogType::Force, "SETUP SANDBOX: cafe.initial_launch = {}", *v);
		else
			cemuLog_log(LogType::Force, "SETUP SANDBOX: cafe.initial_launch not set");
	}

	bool GuardWrite(const fs::path& hostPath, std::string_view what)
	{
		if (!IsActive())
			return true;
		if (_IsInside(_Canonical(hostPath), s_rootCanonical))
			return true;
		static std::atomic<sint32> s_logBudget = 100;
		if (s_logBudget.fetch_sub(1) > 0)
			cemuLog_log(LogType::Force, "sandbox: blocked write to {} ({}): outside the setup sandbox", _pathToUtf8(hostPath), what);
		return false;
	}

	/* create */

	// sys/ (system titles, sys/config) and the system's save data with the accounts: the state of a console before
	// Delete All Content's format. Games (usr/title) and their saves are not copied
	static const char* s_sourceDirs[] = { "sys", "usr/save/system", "usr/save/00050010", "usr/save/00050030" };

	CopyEstimate EstimateCopy(const fs::path& realMlc)
	{
		CopyEstimate e;
		std::error_code ec;
		for (const char* dir : s_sourceDirs)
		{
			fs::path src = realMlc / dir;
			if (!fs::is_directory(src, ec))
				continue;
			for (auto it = fs::recursive_directory_iterator(src, fs::directory_options::skip_permission_denied, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
			{
				if (it->is_regular_file(ec))
				{
					e.bytes += it->file_size(ec);
					e.files++;
				}
			}
		}
		return e;
	}

	// copies one file in chunks so the progress callback can cancel
	static bool _CopyFile(const fs::path& src, const fs::path& dst, uint64& bytesDone, uint64 bytesTotal, const std::function<bool(uint64, uint64)>& progress, std::string& errorOut)
	{
		std::ifstream in(src, std::ios::binary);
		if (!in)
		{
			errorOut = fmt::format("Can't read {}", _pathToUtf8(src));
			return false;
		}
		std::ofstream out(dst, std::ios::binary | std::ios::trunc);
		if (!out)
		{
			errorOut = fmt::format("Can't write {}", _pathToUtf8(dst));
			return false;
		}
		std::vector<char> buffer(4 * 1024 * 1024);
		while (in)
		{
			in.read(buffer.data(), buffer.size());
			std::streamsize n = in.gcount();
			if (n <= 0)
				break;
			out.write(buffer.data(), n);
			if (!out)
			{
				errorOut = fmt::format("Can't write {} (disk full?)", _pathToUtf8(dst));
				return false;
			}
			bytesDone += (uint64)n;
			if (progress && !progress(bytesDone, bytesTotal))
			{
				errorOut = "Cancelled";
				return false;
			}
		}
		return true;
	}

	static bool _CopyTree(const fs::path& src, const fs::path& dst, uint64& bytesDone, uint64 bytesTotal, const std::function<bool(uint64, uint64)>& progress, std::string& errorOut)
	{
		std::error_code ec;
		fs::create_directories(dst, ec);
		for (auto it = fs::recursive_directory_iterator(src, fs::directory_options::skip_permission_denied, ec); it != fs::recursive_directory_iterator(); it.increment(ec))
		{
			if (ec)
			{
				errorOut = fmt::format("Can't list {}: {}", _pathToUtf8(src), ec.message());
				return false;
			}
			fs::path target = dst / it->path().lexically_relative(src);
			if (it->is_directory(ec))
			{
				fs::create_directories(target, ec);
				continue;
			}
			if (!it->is_regular_file(ec))
				continue;
			if (!_CopyFile(it->path(), target, bytesDone, bytesTotal, progress, errorOut))
				return false;
		}
		return true;
	}

	// removes a folder inside the sandbox root, never anything else
	static bool _RemoveInsideRoot(const fs::path& path, std::string& errorOut)
	{
		fs::path root = _Canonical(GetRoot());
		fs::path p = _Canonical(path);
		if (root.filename() != "setup-sandbox" || !_IsInside(p, root) || p == root)
		{
			errorOut = fmt::format("Refusing to delete {}: not inside the setup sandbox", _pathToUtf8(path));
			return false;
		}
		std::error_code ec;
		fs::remove_all(p, ec);
		if (ec)
		{
			errorOut = fmt::format("Can't delete {}: {}", _pathToUtf8(path), ec.message());
			return false;
		}
		return true;
	}

	static void _CreateEmptyUsr(const fs::path& mlc)
	{
		std::error_code ec;
		for (const char* d : { "usr/save/system", "usr/title", "usr/boss" })
			fs::create_directories(mlc / d, ec);
	}

	bool Create(const fs::path& realMlc, const std::function<bool(uint64, uint64)>& progress, std::string& errorOut)
	{
		std::error_code ec;
		fs::path src = _Canonical(realMlc);
		fs::path root = _Canonical(GetRoot());
		if (_IsInside(src, root) || _IsInside(root, src))
		{
			errorOut = "The mlc01 to copy and the setup sandbox overlap. Start Cemu normally (not on the sandbox) to create it.";
			return false;
		}
		if (!fs::is_directory(src / "sys", ec))
		{
			errorOut = fmt::format("{} has no sys folder.", _pathToUtf8(src));
			return false;
		}
		fs::create_directories(GetRoot(), ec);
		if (ec)
		{
			errorOut = fmt::format("Can't create {}: {}", _pathToUtf8(GetRoot()), ec.message());
			return false;
		}
		fs::path tmpMlc = GetRoot() / "mlc01.tmp";
		if (fs::exists(tmpMlc, ec) && !_RemoveInsideRoot(tmpMlc, errorOut))
			return false;
		CopyEstimate estimate = EstimateCopy(src);
		uint64 done = 0;
		for (const char* dir : s_sourceDirs)
		{
			if (!_CopyTree(src / dir, tmpMlc / dir, done, estimate.bytes, progress, errorOut))
			{
				std::string ignored;
				_RemoveInsideRoot(tmpMlc, ignored);
				return false;
			}
		}
		_CreateEmptyUsr(tmpMlc);
		// replace the old sandbox
		for (const fs::path& old : { GetMlcPath(), GetRoot() / "snapshot" })
		{
			if (fs::exists(old, ec) && !_RemoveInsideRoot(old, errorOut))
				return false;
		}
		fs::rename(tmpMlc, GetMlcPath(), ec);
		if (ec)
		{
			errorOut = fmt::format("Can't rename {}: {}", _pathToUtf8(tmpMlc), ec.message());
			return false;
		}
		// snapshot of what setup changes: sys/config and the copied saves
		uint64 snapDone = 0;
		if (fs::is_directory(GetMlcPath() / "sys/config", ec) && !_CopyTree(GetMlcPath() / "sys/config", GetSnapshotConfigPath(), snapDone, 0, nullptr, errorOut))
			return false;
		if (fs::is_directory(GetMlcPath() / "usr", ec) && !_CopyTree(GetMlcPath() / "usr", GetRoot() / "snapshot" / "usr", snapDone, 0, nullptr, errorOut))
			return false;
		std::ofstream info(GetInfoPath(), std::ios::trunc);
		info << "source=" << _pathToUtf8(src) << "\n";
		info << "files=" << estimate.files << "\n";
		info << "bytes=" << estimate.bytes << "\n";
		cemuLog_log(LogType::Force, "SETUP SANDBOX: created {} from {} ({} files, {} MB)", _pathToUtf8(GetMlcPath()), _pathToUtf8(src), estimate.files, estimate.bytes / (1024 * 1024));
		return true;
	}

	/* reset */

	static fs::path GetCafeXmlPath()
	{
		return GetMlcPath() / "sys/config/cafe.xml";
	}

	std::optional<uint32> GetInitialLaunch()
	{
		pugi::xml_document doc;
		if (!doc.load_file(GetCafeXmlPath().c_str()))
			return std::nullopt;
		pugi::xml_node n = doc.child("cafe").child("initial_launch");
		if (!n)
			return std::nullopt;
		std::string s = n.text().as_string();
		boost::trim(s);
		if (s.empty())
			return std::nullopt;
		return (uint32)strtoul(s.c_str(), nullptr, 0);
	}

	static bool _SetInitialLaunch(uint32 value, std::string& errorOut)
	{
		fs::path path = GetCafeXmlPath();
		pugi::xml_document doc;
		std::error_code ec;
		if (fs::exists(path, ec) && !doc.load_file(path.c_str(), pugi::parse_default | pugi::parse_declaration))
		{
			errorOut = fmt::format("Can't parse {}", _pathToUtf8(path));
			return false;
		}
		if (!doc.first_child() || doc.first_child().type() != pugi::node_declaration)
		{
			pugi::xml_node decl = doc.prepend_child(pugi::node_declaration);
			decl.append_attribute("version") = "1.0";
			decl.append_attribute("encoding") = "utf-8";
		}
		pugi::xml_node cafe = doc.child("cafe");
		if (!cafe)
		{
			cafe = doc.append_child("cafe");
			cafe.append_attribute("type") = "complex";
		}
		pugi::xml_node n = cafe.child("initial_launch");
		if (!n)
		{
			n = cafe.append_child("initial_launch");
			n.append_attribute("type") = "unsignedByte";
			n.append_attribute("length") = 1;
		}
		n.text().set(value);
		fs::create_directories(path.parent_path(), ec);
		if (!doc.save_file(path.c_str(), "  ", pugi::format_default, pugi::encoding_utf8))
		{
			errorOut = fmt::format("Can't write {}", _pathToUtf8(path));
			return false;
		}
		return true;
	}

	bool Reset(uint32 initialLaunch, bool restoreSnapshot, std::string& errorOut)
	{
		if (!Exists())
		{
			errorOut = "There is no setup sandbox yet.";
			return false;
		}
		std::error_code ec;
		fs::path usr = GetMlcPath() / "usr";
		if (restoreSnapshot)
		{
			if (!fs::is_directory(GetSnapshotConfigPath(), ec))
			{
				errorOut = "The sandbox has no snapshot of sys/config. Create it again.";
				return false;
			}
			fs::path config = GetMlcPath() / "sys/config";
			if (fs::exists(config, ec) && !_RemoveInsideRoot(config, errorOut))
				return false;
			uint64 done = 0;
			if (!_CopyTree(GetSnapshotConfigPath(), config, done, 0, nullptr, errorOut))
				return false;
			// accounts and saves as copied
			if (fs::exists(usr, ec) && !_RemoveInsideRoot(usr, errorOut))
				return false;
			if (fs::is_directory(GetRoot() / "snapshot" / "usr", ec) && !_CopyTree(GetRoot() / "snapshot" / "usr", usr, done, 0, nullptr, errorOut))
				return false;
			_CreateEmptyUsr(GetMlcPath());
		}
		// 0 and 1 come after the format: no accounts, no saves
		const bool formatted = initialLaunch == 0 || initialLaunch == 1;
		if (formatted)
		{
			if (fs::exists(usr, ec) && !_RemoveInsideRoot(usr, errorOut))
				return false;
			_CreateEmptyUsr(GetMlcPath());
		}
		if (!_SetInitialLaunch(initialLaunch, errorOut))
			return false;
		cemuLog_log(LogType::Force, "SETUP SANDBOX: reset{}{}, cafe.initial_launch = {}", restoreSnapshot ? " (sys/config and saves restored)" : "",
			formatted ? " (usr emptied, like after the format)" : "", initialLaunch);
		return true;
	}

	bool Delete(std::string& errorOut)
	{
		std::error_code ec;
		for (const fs::path& p : { GetMlcPath(), GetRoot() / "snapshot", GetRoot() / "mlc01.tmp" })
		{
			if (fs::exists(p, ec) && !_RemoveInsideRoot(p, errorOut))
				return false;
		}
		fs::remove(GetInfoPath(), ec);
		fs::remove(GetRoot() / "autostart", ec);
		fs::remove(GetRoot() / "title_list_cache.xml", ec);
		return true;
	}

	static std::atomic_bool s_formatDryRun = false;

	void SetFormatDryRun(bool enabled)
	{
		if (s_formatDryRun.exchange(enabled) != enabled)
			cemuLog_log(LogType::Force, "SETUP SANDBOX: format dry run {}", enabled ? "on (FSA removes and renames are logged, not done)" : "off");
	}

	bool IsFormatDryRun()
	{
		return s_formatDryRun && IsActive();
	}

	/* the format (Delete All Content, run by System Settings at jump_to 0x66), only on the sandbox */

	static uint32 s_formatRemovedCount = 0;

	// logs path and everything below it (files and folders), relative to mlc01
	static void _LogRemoval(const fs::path& path, const fs::path& mlc)
	{
		std::error_code ec;
		std::vector<std::string> lines;
		if (fs::is_directory(path, ec))
		{
			for (auto it = fs::recursive_directory_iterator(path, fs::directory_options::skip_permission_denied, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
				lines.emplace_back(fmt::format("format: removing {}{}", _pathToUtf8(it->path().lexically_relative(mlc)), it->is_directory(ec) ? "/" : ""));
			std::sort(lines.begin(), lines.end());
		}
		for (const auto& l : lines)
			cemuLog_log(LogType::Force, "{}", l);
		cemuLog_log(LogType::Force, "format: removing {}{}", _pathToUtf8(path.lexically_relative(mlc)), fs::is_directory(path, ec) ? "/" : "");
		s_formatRemovedCount += (uint32)lines.size() + 1;
	}

	// removes the children of dir, except paths in keep and the folders leading to them
	static void _FormatTree(const fs::path& dir, const fs::path& mlc, const std::vector<fs::path>& keep, std::vector<std::string>& errors)
	{
		std::error_code ec;
		std::vector<fs::path> children;
		for (const auto& it : fs::directory_iterator(dir, ec))
			children.emplace_back(it.path());
		std::sort(children.begin(), children.end());
		for (const auto& child : children)
		{
			const fs::path rel = child.lexically_relative(mlc);
			bool kept = false, containsKept = false;
			for (const auto& k : keep)
			{
				if (rel == k || _IsInside(rel, k))
					kept = true;
				else if (_IsInside(k, rel))
					containsKept = true;
			}
			if (kept)
			{
				cemuLog_log(LogType::Force, "format: keeping {} (exception)", _pathToUtf8(rel));
				continue;
			}
			if (containsKept && fs::is_directory(child, ec))
			{
				_FormatTree(child, mlc, keep, errors);
				continue;
			}
			_LogRemoval(child, mlc);
			std::string error;
			if (!_RemoveInsideRoot(child, error))
				errors.emplace_back(error);
		}
	}

	bool FormatUserData(const std::vector<fs::path>& exceptions)
	{
		if (!IsActive())
		{
			cemuLog_log(LogType::Force, "format: not on the setup sandbox, nothing deleted");
			return false;
		}
		const fs::path mlc = _Canonical(GetMlcPath());
		std::vector<fs::path> keep;
		for (const auto& e : exceptions)
			keep.emplace_back(e.lexically_normal());
		s_formatRemovedCount = 0;
		std::vector<std::string> errors;
		std::error_code ec;
		if (fs::is_directory(mlc / "usr", ec))
			_FormatTree(mlc / "usr", mlc, keep, errors);
		_CreateEmptyUsr(mlc);
		for (const auto& e : errors)
			cemuLog_log(LogType::Force, "format: {}", e);
		cemuLog_log(LogType::Force, "format: user data deleted in the setup sandbox: {} files and folders removed, {} kept as exceptions, {} errors",
			s_formatRemovedCount, keep.size(), errors.size());
		return errors.empty();
	}

	bool DeleteConfigGroup(std::string_view group)
	{
		if (!IsActive())
			return false;
		if (group.empty() || group.find_first_of("/\\.") != std::string_view::npos)
		{
			cemuLog_log(LogType::Force, "format: UC config group \"{}\" not deleted (not a group name)", group);
			return false;
		}
		const fs::path mlc = _Canonical(GetMlcPath());
		const fs::path file = mlc / "sys" / "config" / fmt::format("{}.xml", group);
		std::error_code ec;
		if (!fs::exists(file, ec))
		{
			cemuLog_log(LogType::Force, "format: UC config group {} has no file (sys/config/{}.xml), nothing to delete", group, group);
			return true;
		}
		fs::path root = _Canonical(GetRoot());
		if (!_IsInside(_Canonical(file), root))
			return false;
		fs::remove(file, ec);
		cemuLog_log(LogType::Force, "format: removing sys/config/{}.xml{}", group, ec ? fmt::format(" failed: {}", ec.message()) : "");
		return !ec;
	}

	std::vector<fs::path> FindFilesNamed(std::string_view fileName)
	{
		std::vector<fs::path> result;
		if (!IsActive())
			return result;
		const fs::path mlc = _Canonical(GetMlcPath());
		std::error_code ec;
		for (const char* top : { "sys", "usr" })
		{
			for (auto it = fs::recursive_directory_iterator(mlc / top, fs::directory_options::skip_permission_denied, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
			{
				if (boost::iequals(_pathToUtf8(it->path().filename()), fileName))
					result.emplace_back(it->path());
			}
			ec.clear();
		}
		return result;
	}

	void SetAutostart()
	{
		std::ofstream f(GetRoot() / "autostart", std::ios::trunc);
		f << "1\n";
	}

	bool ConsumeAutostart()
	{
		std::error_code ec;
		fs::path p = GetRoot() / "autostart";
		if (!fs::exists(p, ec))
			return false;
		fs::remove(p, ec);
		return true;
	}
}
