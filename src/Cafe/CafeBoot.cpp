#include "Cafe/CafeBoot.h"
#include "Cafe/TitleList/TitleList.h"
#include "Cafe/TitleList/TitleInfo.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "util/helpers/helpers.h"
#include "Common/FileStream.h"
#include <pugixml.hpp>
#include <boost/algorithm/string.hpp>

/* Booting like a console ("Launch Cafe OS")

   What a real Wii U runs between power-on and the Wii U Menu:
   1) boot0 -> boot1 -> IOSU (fw.img). IOSU's MCP reads /sys/config/system.xml: default_os_id (the OS title,
      00050010-1000400A) and default_title_id (the Wii U Menu of the console's region, 00050010-10040x00). MCP then starts
      the Cafe OS kernel. Cemu's IOSU is already "up" when a title starts, so nothing of this step needs emulating.
   2) The kernel starts root.rpx (code/ of the OS title, no cos.xml) as the first PowerPC process. root draws the boot
      splash and plays the boot sound (transition audio), clears the process memory areas, sets up AVM/netconf/UVD and
      input, then starts the "master title" (the Wii U Menu) with OSLaunchTitlel. It stays resident: it waits for the
      master title's exit, restarts it after a crash, handles standby, shutdown and reboot.
   3) The splash and boot sound are splash.z and sound.z in system data title 0005001b-10057000. root reads no files,
      so they reach it through the kernel (probably the shared data area, __OSRootLoadShared/OSGetSharedData).
   Eco mode runs ecop (00050010-10066000, eco_process.rpx) instead.

   What Cemu does: reads the boot config, writes a boot survey to log.txt, then runs root.rpx as title OS_TITLE_ID
   (standalone launch of the extracted OS title). root's OSLaunchTitlel becomes a normal title switch to the master
   title (coreinit_Root.cpp). If root panics, sends a fatal error or hasn't started a title after a few seconds, Cemu
   starts the default title directly. Without an extracted root.rpx the default title is started directly.
   "Fast boot to Wii U Menu" skips all of this.

   Known gap: root doesn't stay resident (Cemu runs one title at a time), so crash auto-restart, standby and reboot are
   missing. Intended fix: keep root as a suspended background process with the process-suspend system
   (CafeProcess.cpp), resumed when the master title exits or crashes. */

// rpl.cpp: file from code/ of the system libraries title (00050010-1000400A), extracted or NUS
extern std::optional<std::vector<uint8>> RPLLoader_GetFirmwareLibrary(std::string_view fileName);

namespace CafeBoot
{
	static bool LoadSysConfig(std::string_view group, pugi::xml_document& doc)
	{
		fs::path path = ActiveSettings::GetMlcPath("sys/config/{}.xml", group);
		std::error_code ec;
		if (!fs::exists(path, ec))
			return false;
		return (bool)doc.load_file(path.c_str());
	}

	static std::optional<TitleId> ParseTitleId(std::string s)
	{
		boost::trim(s);
		boost::erase_all(s, "-");
		if (s.empty() || s.size() > 16)
			return std::nullopt;
		for (char c : s)
			if (!isxdigit((unsigned char)c))
				return std::nullopt;
		TitleId id = std::stoull(s, nullptr, 16);
		if (id == 0)
			return std::nullopt;
		return id;
	}

	static bool IsTitleInstalled(TitleId titleId)
	{
		TitleInfo titleInfo;
		return CafeTitleList::GetFirstByTitleId(titleId, titleInfo) && titleInfo.IsValid();
	}

	static std::string GetTitleName(TitleId titleId)
	{
		TitleInfo titleInfo;
		if (!CafeTitleList::GetFirstByTitleId(titleId, titleInfo))
			return "?";
		return titleInfo.GetMetaTitleName();
	}

	std::optional<TitleId> FindDefaultTitle()
	{
		pugi::xml_document doc;
		if (LoadSysConfig("system", doc))
		{
			if (auto id = ParseTitleId(doc.child("system").child("default_title_id").text().as_string()); id && IsTitleInstalled(*id))
				return id;
		}
		for (TitleId id : { 0x0005001010040000ull, 0x0005001010040100ull, 0x0005001010040200ull })
		{
			if (IsTitleInstalled(id))
				return id;
		}
		return std::nullopt;
	}

	/* boot config */

	struct BootConfig
	{
		bool hasSystemXml{};
		bool hasCafeXml{};
		std::optional<uint32> initialLaunch; // cafe.initial_launch, nullopt if not in cafe.xml
		std::optional<uint32> fastBoot;
		std::optional<uint32> eco;
	};

	// logs the scalar elements below node as "a.b = value (type)"
	static void LogXmlValues(std::string_view label, pugi::xml_node node, const std::string& prefix, sint32 depth, sint32& budget)
	{
		for (pugi::xml_node child : node.children())
		{
			if (child.type() != pugi::node_element)
				continue;
			std::string name = prefix.empty() ? child.name() : fmt::format("{}.{}", prefix, child.name());
			bool hasElementChildren = false;
			for (pugi::xml_node c : child.children())
				hasElementChildren |= c.type() == pugi::node_element;
			if (hasElementChildren)
			{
				if (depth > 0)
					LogXmlValues(label, child, name, depth - 1, budget);
				else if (budget-- > 0)
					cemuLog_log(LogType::Force, "{}: {} = (...)", label, name);
				continue;
			}
			if (budget-- <= 0)
				return;
			std::string value = child.text().as_string();
			boost::replace_all(value, "\n", " ");
			const char* type = child.attribute("type").as_string();
			cemuLog_log(LogType::Force, "{}: {} = {}{}", label, name, value, *type ? fmt::format(" ({})", type) : "");
		}
	}

	static std::optional<uint32> ReadUInt(pugi::xml_node node)
	{
		if (!node)
			return std::nullopt;
		std::string s = node.text().as_string();
		boost::trim(s);
		if (s.empty())
			return std::nullopt;
		return (uint32)strtoul(s.c_str(), nullptr, 0);
	}

	static BootConfig ReadBootConfig()
	{
		BootConfig cfg;
		pugi::xml_document systemXml;
		cfg.hasSystemXml = LoadSysConfig("system", systemXml);
		if (cfg.hasSystemXml)
		{
			sint32 budget = 64;
			LogXmlValues("boot: system.xml", systemXml.child("system"), "", 2, budget);
		}
		else
			cemuLog_log(LogType::Force, "boot: no mlc01/sys/config/system.xml (the console's copy says which OS and default title to start)");

		pugi::xml_document cafeXml;
		cfg.hasCafeXml = LoadSysConfig("cafe", cafeXml);
		pugi::xml_node cafe = cafeXml.child("cafe");
		cfg.initialLaunch = ReadUInt(cafe.child("initial_launch"));
		cfg.fastBoot = ReadUInt(cafe.child("fast_boot"));
		cfg.eco = ReadUInt(cafe.child("eco"));
		if (!cfg.hasCafeXml)
			cemuLog_log(LogType::Force, "boot: no mlc01/sys/config/cafe.xml, Cemu's defaults apply (initial_launch 2, fast_boot 0, eco 0)");
		for (const char* item : { "initial_launch", "fast_boot", "eco", "version", "eula_agree", "eula_version", "language", "cntry_reg" })
		{
			pugi::xml_node n = cafe.child(item);
			if (n)
				cemuLog_log(LogType::Force, "boot: cafe.xml: {} = {} ({})", item, n.text().as_string(), n.attribute("type").as_string());
			else if (cfg.hasCafeXml)
				cemuLog_log(LogType::Force, "boot: cafe.xml: {} not set", item);
		}
		return cfg;
	}

	/* root.rpx analysis: imports and notable strings, so we know what the root process needs before running it */

	static uint32 _be32(const uint8* p) { return ((uint32)p[0] << 24) | ((uint32)p[1] << 16) | ((uint32)p[2] << 8) | p[3]; }
	static uint16 _be16(const uint8* p) { return (uint16)((p[0] << 8) | p[1]); }

	struct RpxSection
	{
		uint32 nameOffset, type, flags, offset, size, link;
		std::vector<uint8> data;
		std::string name;
	};

	constexpr uint32 SHT_SYMTAB_ = 2;
	constexpr uint32 SHT_NOBITS_ = 8;
	constexpr uint32 SHT_RPL_IMPORTS_ = 0x80000002;
	constexpr uint32 SHF_EXECINSTR_ = 0x4;
	constexpr uint32 SHF_RPL_ZLIB_ = 0x08000000;

	static std::string _readCString(const std::vector<uint8>& data, uint32 offset)
	{
		std::string s;
		while (offset < data.size() && data[offset] != 0 && s.size() < 256)
			s.push_back((char)data[offset++]);
		return s;
	}

	static void AnalyzeRootRpx(const std::vector<uint8>& file)
	{
		if (file.size() < 0x34 || file[0] != 0x7F || file[1] != 'E' || file[2] != 'L' || file[3] != 'F' || file[4] != 1 || file[5] != 2)
		{
			cemuLog_log(LogType::Force, "boot: root.rpx is not a big-endian ELF32 file");
			return;
		}
		uint32 shOff = _be32(file.data() + 0x20);
		uint16 shEntSize = _be16(file.data() + 0x2E);
		uint16 shNum = _be16(file.data() + 0x30);
		uint16 shStrNdx = _be16(file.data() + 0x32);
		if (shEntSize < 40 || (uint64)shOff + (uint64)shNum * shEntSize > file.size())
		{
			cemuLog_log(LogType::Force, "boot: root.rpx has an invalid section table");
			return;
		}
		std::vector<RpxSection> sections(shNum);
		for (uint32 i = 0; i < shNum; i++)
		{
			const uint8* sh = file.data() + shOff + i * shEntSize;
			RpxSection& s = sections[i];
			s.nameOffset = _be32(sh + 0x00);
			s.type = _be32(sh + 0x04);
			s.flags = _be32(sh + 0x08);
			s.offset = _be32(sh + 0x10);
			s.size = _be32(sh + 0x14);
			s.link = _be32(sh + 0x18);
			if (s.type == SHT_NOBITS_ || s.size == 0 || s.offset == 0 || (uint64)s.offset + s.size > file.size())
				continue;
			if (s.flags & SHF_RPL_ZLIB_)
			{
				if (s.size < 4)
					continue;
				std::vector<uint8> compressed(file.begin() + s.offset + 4, file.begin() + s.offset + s.size);
				auto decompressed = zlibDecompress(compressed, std::max<uint32>(_be32(file.data() + s.offset), 0x100));
				if (decompressed)
					s.data = std::move(*decompressed);
			}
			else
				s.data.assign(file.begin() + s.offset, file.begin() + s.offset + s.size);
		}
		if (shStrNdx < shNum)
		{
			for (auto& s : sections)
				s.name = _readCString(sections[shStrNdx].data, s.nameOffset);
		}

		// imports: symbols whose section is an import section (.fimport_<lib> functions, .dimport_<lib> data)
		std::map<std::string, std::set<std::string>> funcImports, dataImports;
		for (auto& symtab : sections)
		{
			if (symtab.type != SHT_SYMTAB_ || symtab.link >= sections.size())
				continue;
			const std::vector<uint8>& strtab = sections[symtab.link].data;
			for (size_t off = 0; off + 16 <= symtab.data.size(); off += 16)
			{
				const uint8* sym = symtab.data.data() + off;
				uint16 shndx = _be16(sym + 14);
				if (shndx >= sections.size() || sections[shndx].type != SHT_RPL_IMPORTS_)
					continue;
				const RpxSection& impSection = sections[shndx];
				std::string lib = impSection.data.size() > 8 ? _readCString(impSection.data, 8) : "";
				if (lib.empty())
				{
					lib = impSection.name;
					if (lib.size() > 9)
						lib = lib.substr(9);
				}
				std::string name = _readCString(strtab, _be32(sym));
				if (name.empty())
					continue;
				if (boost::starts_with(impSection.name, ".dimport_"))
					dataImports[lib].emplace(name);
				else
					funcImports[lib].emplace(name);
			}
		}
		auto logImports = [](const char* kind, const std::map<std::string, std::set<std::string>>& imports) {
			for (auto& [lib, names] : imports)
			{
				std::vector<std::string> list(names.begin(), names.end());
				for (size_t i = 0; i < list.size(); i += 16)
				{
					size_t end = std::min(list.size(), i + 16);
					cemuLog_log(LogType::Force, "boot: root.rpx imports {} from {} ({}/{}): {}", kind, lib, end, list.size(),
						fmt::join(list.begin() + i, list.begin() + end, ", "));
				}
			}
		};
		cemuLog_log(LogType::Force, "boot: root.rpx: {} sections, imports from {} libraries", shNum, funcImports.size());
		logImports("functions", funcImports);
		logImports("data", dataImports);

		// notable strings in data sections: paths, file names and boot-related words (where the boot logo comes from)
		static const char* s_keywords[] = { "/vol/", "/dev/", ".xml", ".rpx", ".rpl", ".szs", ".arc", ".bflim", ".bflyt", ".bfsar",
			".bfstm", ".tga", ".bin", ".dat", ".h264", ".mp4", "boot", "logo", "eco", "fast", "initial", "launch", "setup", "menu",
			"quick", "wait", "splash", "movie", "standby", "title", "power", "shutdown" };
		std::set<std::string> seen;
		sint32 budget = 160;
		for (uint32 sectionIndex = 0; sectionIndex < sections.size(); sectionIndex++)
		{
			const RpxSection& s = sections[sectionIndex];
			if (s.type == SHT_NOBITS_ || (s.flags & SHF_EXECINSTR_) || s.type == SHT_SYMTAB_ || s.type >= 0x80000000 || sectionIndex == shStrNdx)
				continue;
			if (s.name == ".strtab" || s.name == ".shstrtab")
				continue;
			std::string cur;
			for (size_t i = 0; i <= s.data.size() && budget > 0; i++)
			{
				uint8 c = i < s.data.size() ? s.data[i] : 0;
				if (c >= 0x20 && c < 0x7F)
				{
					cur.push_back((char)c);
					continue;
				}
				if (cur.size() >= 5 && !seen.contains(cur))
				{
					std::string lower = boost::to_lower_copy(cur);
					for (const char* kw : s_keywords)
					{
						if (lower.find(kw) != std::string::npos)
						{
							seen.emplace(cur);
							cemuLog_log(LogType::Force, "boot: root.rpx string ({}): \"{}\"", s.name, cur);
							budget--;
							break;
						}
					}
				}
				cur.clear();
			}
		}
		if (budget <= 0)
			cemuLog_log(LogType::Force, "boot: root.rpx: more strings not logged");
	}

	static void SurveyOSTitle()
	{
		cemuLog_log(LogType::Force, "boot: OS title 00050010-1000400A (system libraries, root.rpx):");
		for (const char* xmlName : { "app.xml", "cos.xml" })
		{
			auto data = RPLLoader_GetFirmwareLibrary(xmlName);
			if (!data)
			{
				cemuLog_log(LogType::Force, "boot: OS title: no code/{}", xmlName);
				continue;
			}
			pugi::xml_document doc;
			if (!doc.load_buffer(data->data(), data->size()))
			{
				cemuLog_log(LogType::Force, "boot: OS title: cannot parse code/{}", xmlName);
				continue;
			}
			sint32 budget = 40;
			LogXmlValues(fmt::format("boot: OS title {}", xmlName), doc.document_element(), "", 0, budget);
		}
		auto rootRpx = RPLLoader_GetFirmwareLibrary("root.rpx");
		if (!rootRpx)
		{
			cemuLog_log(LogType::Force, "boot: OS title: no code/root.rpx (the OS title is on the SLC; place it in mlc01/sys/title/00050010/1000400A)");
			return;
		}
		cemuLog_log(LogType::Force, "boot: root.rpx: {} bytes", rootRpx->size());
		AnalyzeRootRpx(*rootRpx);
	}

	static std::optional<fs::path> FindChildCaseInsensitive(const fs::path& dir, std::string_view name)
	{
		std::error_code ec;
		for (auto& entry : fs::directory_iterator(dir, ec))
		{
			if (boost::iequals(_pathToUtf8(entry.path().filename()), name))
				return entry.path();
		}
		return std::nullopt;
	}

	// every installed system title (mlc01/sys/title/<type>/<id>): name, main executable and for system data its files
	static void SurveySystemTitles()
	{
		fs::path sysTitle = ActiveSettings::GetMlcPath("sys/title");
		std::error_code ec;
		if (!fs::is_directory(sysTitle, ec))
		{
			cemuLog_log(LogType::Force, "boot: no mlc01/sys/title");
			return;
		}
		std::vector<fs::path> titleDirs;
		for (auto& typeDir : fs::directory_iterator(sysTitle, ec))
		{
			if (!typeDir.is_directory(ec))
				continue;
			for (auto& idDir : fs::directory_iterator(typeDir.path(), ec))
			{
				if (idDir.is_directory(ec))
					titleDirs.emplace_back(idDir.path());
			}
		}
		std::sort(titleDirs.begin(), titleDirs.end());
		cemuLog_log(LogType::Force, "boot: {} system titles in mlc01/sys/title:", titleDirs.size());
		sint32 budget = 250;
		for (const fs::path& dir : titleDirs)
		{
			if (budget-- <= 0)
			{
				cemuLog_log(LogType::Force, "boot: more system titles not logged");
				break;
			}
			std::string id = fmt::format("{}-{}", _pathToUtf8(dir.parent_path().filename()), _pathToUtf8(dir.filename()));
			auto codeDir = FindChildCaseInsensitive(dir, "code");
			auto contentDir = FindChildCaseInsensitive(dir, "content");
			auto metaDir = FindChildCaseInsensitive(dir, "meta");
			const char* format = (codeDir || contentDir || metaDir) ? "extracted" : (FindChildCaseInsensitive(dir, "title.tmd") ? "NUS" : "empty");
			std::string name, argstr;
			if (metaDir)
			{
				if (auto metaXml = FindChildCaseInsensitive(*metaDir, "meta.xml"))
				{
					pugi::xml_document doc;
					if (doc.load_file(metaXml->c_str()))
					{
						pugi::xml_node menu = doc.child("menu");
						name = menu.child("longname_en").text().as_string();
						if (name.empty())
							name = menu.child("shortname_en").text().as_string();
						boost::replace_all(name, "\n", " ");
					}
				}
			}
			if (codeDir)
			{
				if (auto cosXml = FindChildCaseInsensitive(*codeDir, "cos.xml"))
				{
					pugi::xml_document doc;
					if (doc.load_file(cosXml->c_str()))
						argstr = doc.child("app").child("argstr").text().as_string();
				}
			}
			std::string files;
			if (contentDir && boost::iequals(_pathToUtf8(dir.parent_path().filename()), "0005001b"))
			{
				std::vector<std::string> names;
				for (auto& e : fs::directory_iterator(*contentDir, ec))
					names.emplace_back(_pathToUtf8(e.path().filename()) + (e.is_directory(ec) ? "/" : ""));
				std::sort(names.begin(), names.end());
				size_t shown = std::min<size_t>(names.size(), 8);
				files = fmt::format(" content: {}{}", fmt::join(names.begin(), names.begin() + shown, " "),
					names.size() > shown ? fmt::format(" (+{} more)", names.size() - shown) : "");
			}
			cemuLog_log(LogType::Force, "boot: title {} [{}]{}{}{}", id, format, name.empty() ? "" : fmt::format(" \"{}\"", name),
				argstr.empty() ? "" : fmt::format(" rpx={}", argstr), files);
		}
	}

	/* first-time setup: a console whose cafe.initial_launch is 0xFF (after a format) runs first-time setup instead of
	   the Wii U Menu. That is the System Manager phase; until then the Wii U Menu is launched */
	static bool NeedsInitialSetup(const BootConfig& cfg)
	{
		return cfg.initialLaunch.has_value() && *cfg.initialLaunch == 0xFF;
	}

	static std::optional<TitleId> LaunchInitialSetup(const BootConfig& cfg)
	{
		cemuLog_log(LogType::Force, "boot: cafe.initial_launch is 0x{:x}: a console would run first-time setup; not supported yet, launching the default title", *cfg.initialLaunch);
		return std::nullopt;
	}

	static TitleId s_bootDefaultTitle = 0;

	TitleId GetBootDefaultTitle()
	{
		if (s_bootDefaultTitle == 0)
			s_bootDefaultTitle = FindDefaultTitle().value_or(0x0005001010040100ull);
		return s_bootDefaultTitle;
	}

	// root.rpx as a file Cemu can launch: only an extracted OS title in mlc01 (a NUS-format title can't be launched yet)
	static std::optional<fs::path> FindExtractedRootRpx()
	{
		fs::path dir = ActiveSettings::GetMlcPath();
		for (std::string_view c : { "sys", "title", "00050010", "1000400a", "code", "root.rpx" })
		{
			auto child = FindChildCaseInsensitive(dir, c);
			if (!child)
				return std::nullopt;
			dir = *child;
		}
		return dir;
	}

	// the boot splash and boot sound (system data title 0005001b-10057000). How root gets them is not known yet
	// (probably the kernel loads them into the shared data area, see __OSRootLoadShared): log their format
	static void SurveySplashData()
	{
		for (const char* name : { "splash.z", "sound.z" })
		{
			fs::path path = ActiveSettings::GetMlcPath("sys/title/0005001b/10057000/content/{}", name);
			auto data = FileStream::LoadIntoMemory(path);
			if (!data)
			{
				cemuLog_log(LogType::Force, "boot: no {} (title 0005001b-10057000)", name);
				continue;
			}
			std::string head;
			for (size_t i = 0; i < std::min<size_t>(data->size(), 16); i++)
				head += fmt::format("{:02x}", (*data)[i]);
			cemuLog_log(LogType::Force, "boot: {}: {} bytes, starts with {}", name, data->size(), head);
			// zlib stream, possibly after a 4-byte size (like RPX sections)
			for (size_t skip : { 0, 4 })
			{
				if (data->size() <= skip)
					continue;
				std::vector<uint8> compressed(data->begin() + skip, data->end());
				auto decompressed = zlibDecompress(compressed, 0x100000);
				if (!decompressed)
					continue;
				std::string dhead;
				for (size_t i = 0; i < std::min<size_t>(decompressed->size(), 32); i++)
					dhead += fmt::format("{:02x}", (*decompressed)[i]);
				cemuLog_log(LogType::Force, "boot: {}: zlib at +{} -> {} bytes, starts with {}{}", name, skip, decompressed->size(), dhead,
					skip == 4 ? fmt::format(" (size field 0x{:08x})", ((uint32)(*data)[0] << 24) | ((uint32)(*data)[1] << 16) | ((uint32)(*data)[2] << 8) | (*data)[3]) : "");
				break;
			}
		}
	}

	BootResult PrepareBoot()
	{
		CafeTitleList::WaitForMandatoryScan();
		cemuLog_log(LogType::Force, "------- Launch Cafe OS -------");
		s_bootDefaultTitle = 0;
		BootResult result;
		auto defaultTitle = FindDefaultTitle();
		if (!defaultTitle)
		{
			cemuLog_log(LogType::Force, "boot: no Wii U Menu installed (00050010-10040x00 in mlc01/sys/title)");
			result.error = "The Wii U Menu isn't installed.\nCafe OS needs the Wii U Menu title (00050010-10040000, -10040100 or -10040200) in mlc01/sys/title from your console.";
			return result;
		}
		s_bootDefaultTitle = *defaultTitle;
		result.success = true;
		result.titleId = *defaultTitle;
		if (GetConfig().fast_boot_wiiu_menu)
		{
			cemuLog_log(LogType::Force, "boot: \"Fast boot to Wii U Menu\" is on, skipping the boot sequence, starting {:016x} ({})", *defaultTitle, GetTitleName(*defaultTitle));
			return result;
		}
		BootConfig cfg = ReadBootConfig();
		SurveyOSTitle();
		SurveySystemTitles();
		SurveySplashData();
		if (cfg.eco.value_or(0) != 0)
			cemuLog_log(LogType::Force, "boot: cafe.eco is {} (eco mode; the console runs ecop, 00050010-10066000)", *cfg.eco);
		if (cfg.fastBoot.value_or(0) != 0)
			cemuLog_log(LogType::Force, "boot: cafe.fast_boot is {} (meaning unknown)", *cfg.fastBoot);
		if (NeedsInitialSetup(cfg))
		{
			if (auto setupTitle = LaunchInitialSetup(cfg))
			{
				result.titleId = *setupTitle;
				return result;
			}
		}
		if (auto rootRpx = FindExtractedRootRpx())
		{
			result.rootRpxPath = *rootRpx;
			cemuLog_log(LogType::Force, "boot: starting the root process ({}), it starts the master title; default title {:016x} ({})", _pathToUtf8(*rootRpx), *defaultTitle, GetTitleName(*defaultTitle));
		}
		else
			cemuLog_log(LogType::Force, "boot: no extracted mlc01/sys/title/00050010/1000400A/code/root.rpx, starting {:016x} ({}) directly", *defaultTitle, GetTitleName(*defaultTitle));
		cemuLog_log(LogType::Force, "------------------------------");
		return result;
	}
}
