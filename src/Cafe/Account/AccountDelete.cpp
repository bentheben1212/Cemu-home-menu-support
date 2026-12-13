#include "AccountDelete.h"
#include "Account.h"
#include "config/ActiveSettings.h"
#include <pugixml.hpp>
#include <ctime>

namespace AccountDelete
{
	static bool _IsHexName(const std::string& name, size_t length)
	{
		if (name.size() != length)
			return false;
		for (char c : name)
			if (!isxdigit((unsigned char)c))
				return false;
		return true;
	}

	// calls cb(titleHigh, titleLow, titleFolder) for each mlc01/<base>/<8 hex>/<8 hex>/ folder
	template<typename TCallback>
	static void _ForEachTitleFolder(const fs::path& base, TCallback cb)
	{
		std::error_code ec;
		if (!fs::is_directory(base, ec))
			return;
		for (const auto& high : fs::directory_iterator(base, ec))
		{
			const std::string highName = high.path().filename().string();
			if (!_IsHexName(highName, 8) || !high.is_directory(ec))
				continue;
			std::error_code ec2;
			for (const auto& low : fs::directory_iterator(high.path(), ec2))
			{
				const std::string lowName = low.path().filename().string();
				if (!_IsHexName(lowName, 8) || !low.is_directory(ec2))
					continue;
				cb((uint32)std::stoul(highName, nullptr, 16), (uint32)std::stoul(lowName, nullptr, 16), low.path());
			}
		}
	}

	// the user's folders in usr/save and usr/boss
	static std::vector<fs::path> _GetUserFolders(uint32 persistentId, DataSummary* summary)
	{
		const std::string idName = fmt::format("{:08x}", persistentId);
		std::vector<fs::path> result;
		std::error_code ec;
		_ForEachTitleFolder(ActiveSettings::GetMlcPath("usr/save"), [&](uint32 high, uint32 low, const fs::path& titleFolder) {
			fs::path userFolder = titleFolder / "user" / idName;
			if (fs::is_directory(userFolder, ec))
			{
				result.emplace_back(userFolder);
				if (summary)
					summary->titlesWithSaveData.emplace_back(((uint64)high << 32) | low);
			}
		});
		_ForEachTitleFolder(ActiveSettings::GetMlcPath("usr/boss"), [&](uint32 high, uint32 low, const fs::path& titleFolder) {
			for (const fs::path& userFolder : { titleFolder / "user" / idName, titleFolder / "user" / "common" / idName })
			{
				if (fs::is_directory(userFolder, ec))
				{
					result.emplace_back(userFolder);
					if (summary)
						summary->bossFolders++;
				}
			}
		});
		return result;
	}

	DataSummary GetDataSummary(uint32 persistentId)
	{
		DataSummary summary;
		_GetUserFolders(persistentId, &summary);
		return summary;
	}

	// moves an mlc01 file or folder to the same relative path inside the backup folder
	static bool _MoveToBackup(const fs::path& source, const fs::path& backupRoot, std::string& errorOut)
	{
		std::error_code ec;
		const fs::path mlc = ActiveSettings::GetMlcPath();
		fs::path relative = fs::relative(source, mlc, ec);
		if (ec || relative.empty() || relative.begin()->string() == "..")
		{
			errorOut = fmt::format("{} is not inside the MLC folder", _pathToUtf8(source));
			return false;
		}
		const fs::path target = backupRoot / relative;
		fs::create_directories(target.parent_path(), ec);
		ec.clear();
		fs::rename(source, target, ec);
		if (!ec)
			return true;
		// another file system: copy, then remove
		std::error_code copyError;
		fs::copy(source, target, fs::copy_options::recursive | fs::copy_options::overwrite_existing, copyError);
		if (copyError)
		{
			errorOut = fmt::format("moving {} failed: {} / {}", _pathToUtf8(source), ec.message(), copyError.message());
			fs::remove_all(target, copyError);
			return false;
		}
		fs::remove_all(source, ec);
		if (ec)
		{
			errorOut = fmt::format("{} was copied to the backup but could not be removed: {}", _pathToUtf8(source), ec.message());
			return false;
		}
		return true;
	}

	// takes the user's <account persistentId="..."> entry out of every title's meta/saveinfo.xml (last played times).
	// The original file is copied to the backup first
	static uint32 _RemoveSaveInfoEntries(uint32 persistentId, const fs::path& backupRoot)
	{
		const std::string idName = fmt::format("{:08x}", persistentId);
		const fs::path mlc = ActiveSettings::GetMlcPath();
		uint32 count = 0;
		std::error_code ec;
		_ForEachTitleFolder(ActiveSettings::GetMlcPath("usr/save"), [&](uint32 high, uint32 low, const fs::path& titleFolder) {
			const fs::path saveInfo = titleFolder / "meta" / "saveinfo.xml";
			if (!fs::is_regular_file(saveInfo, ec))
				return;
			pugi::xml_document doc;
			if (!doc.load_file(saveInfo.c_str(), pugi::parse_default | pugi::parse_declaration))
				return;
			pugi::xml_node info = doc.child("info");
			std::vector<pugi::xml_node> entries;
			for (pugi::xml_node account = info.child("account"); account; account = account.next_sibling("account"))
			{
				if (boost::iequals(account.attribute("persistentId").as_string(), idName))
					entries.emplace_back(account);
			}
			if (entries.empty())
				return;
			const fs::path backupCopy = backupRoot / fs::relative(saveInfo, mlc, ec);
			fs::create_directories(backupCopy.parent_path(), ec);
			fs::copy_file(saveInfo, backupCopy, fs::copy_options::overwrite_existing, ec);
			for (auto& entry : entries)
				info.remove_child(entry);
			if (doc.save_file(saveInfo.c_str(), "  ", pugi::format_default, pugi::encoding_utf8))
				count++;
			else
				cemuLog_log(LogType::Force, "Delete user: could not update {}", _pathToUtf8(saveInfo));
		});
		return count;
	}

	static std::string _HexOnlyLower(std::string_view text)
	{
		std::string r;
		for (char c : text)
			if (isxdigit((unsigned char)c))
				r.push_back((char)tolower((unsigned char)c));
		return r;
	}

	// the account's slot in the system config: the s_acctNN.xml whose uuid is the account's UUID. Returns 0 if none
	static uint32 _FindConfigSlot(const std::array<uint8, 16>& uuid)
	{
		std::string uuidHex;
		for (uint8 b : uuid)
			uuidHex += fmt::format("{:02x}", b);
		if (uuidHex == std::string(32, '0'))
			return 0;
		for (uint32 slot = 1; slot <= 12; slot++)
		{
			const std::string group = fmt::format("s_acct{:02}", slot);
			const fs::path path = ActiveSettings::GetMlcPath("sys/config/{}.xml", group);
			std::error_code ec;
			if (!fs::is_regular_file(path, ec))
				continue;
			pugi::xml_document doc;
			if (!doc.load_file(path.c_str()))
				continue;
			pugi::xml_node uuidNode = doc.child(group.c_str()).child("uuid");
			if (uuidNode && _HexOnlyLower(uuidNode.text().as_string()) == uuidHex)
				return slot;
		}
		return 0;
	}

	bool DeleteUserData(uint32 persistentId, const std::array<uint8, 16>& uuid, std::string& errorOut)
	{
		errorOut.clear();
		if (persistentId < Account::kMinPersistendId)
		{
			errorOut = fmt::format("{:08x} is not a valid persistent ID", persistentId);
			return false;
		}
		const std::time_t now = std::time(nullptr);
		std::tm tm{};
#if BOOST_OS_WINDOWS
		localtime_s(&tm, &now);
#else
		localtime_r(&now, &tm);
#endif
		const fs::path backupRoot = ActiveSettings::GetMlcPath("cemu_deleted_users/{:08x}-{:04}{:02}{:02}-{:02}{:02}{:02}", persistentId,
			tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
		cemuLog_log(LogType::Force, "Delete user {:08x}: moving the user's data to {}", persistentId, _pathToUtf8(backupRoot));

		// the account folder first: account.dat (with the Mii) and the Mii images
		const fs::path accountFolder = Account::GetFileName(persistentId).parent_path();
		std::error_code ec;
		if (!fs::is_directory(accountFolder, ec))
		{
			errorOut = fmt::format("the account folder {} does not exist", _pathToUtf8(accountFolder));
			return false;
		}
		if (!_MoveToBackup(accountFolder, backupRoot, errorOut))
		{
			cemuLog_log(LogType::Force, "Delete user {:08x}: {}. Nothing was deleted", persistentId, errorOut);
			return false;
		}
		cemuLog_log(LogType::Force, "Delete user {:08x}: account folder moved", persistentId);

		// save data and SpotPass data of every title
		uint32 moved = 0, failed = 0;
		for (const fs::path& folder : _GetUserFolders(persistentId, nullptr))
		{
			std::string error;
			if (_MoveToBackup(folder, backupRoot, error))
				moved++;
			else
			{
				failed++;
				cemuLog_log(LogType::Force, "Delete user {:08x}: {}", persistentId, error);
			}
		}
		cemuLog_log(LogType::Force, "Delete user {:08x}: {} save/SpotPass folders moved, {} failed", persistentId, moved, failed);

		uint32 saveInfoCount = _RemoveSaveInfoEntries(persistentId, backupRoot);
		cemuLog_log(LogType::Force, "Delete user {:08x}: removed from {} saveinfo.xml files", persistentId, saveInfoCount);

		// the slot's system config (per-account settings and parental controls); next time they are read the defaults apply
		uint32 configSlot = _FindConfigSlot(uuid);
		if (configSlot != 0)
		{
			for (const std::string& group : { fmt::format("s_acct{:02}", configSlot), fmt::format("p_acct{}", configSlot) })
			{
				const fs::path path = ActiveSettings::GetMlcPath("sys/config/{}.xml", group);
				if (!fs::is_regular_file(path, ec))
					continue;
				std::string error;
				if (_MoveToBackup(path, backupRoot, error))
					cemuLog_log(LogType::Force, "Delete user {:08x}: system config {}.xml moved", persistentId, group);
				else
					cemuLog_log(LogType::Force, "Delete user {:08x}: {}", persistentId, error);
			}
		}
		else
			cemuLog_log(LogType::Force, "Delete user {:08x}: no s_acctNN.xml with the account's UUID, system config left as it is", persistentId);

		if (failed != 0)
			errorOut = fmt::format("{} folders could not be moved (see log.txt)", failed);
		cemuLog_log(LogType::Force, "Delete user {:08x}: done. The Mii stays in Mii Maker. To undo, move the folders in {} back into the MLC folder", persistentId, _pathToUtf8(backupRoot));
		return true;
	}
}
