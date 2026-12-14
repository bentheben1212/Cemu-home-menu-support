#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/OS/libs/nn_common.h"
#include "nn_ac.h"
#include "Common/socket.h"
#include "Common/FileStream.h"
#include "Cafe/SetupSandbox.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "util/helpers/helpers.h"
#include <curl/curl.h>

#if BOOST_OS_WINDOWS
#include <iphlpapi.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif
#if BOOST_OS_LINUX
#include <ifaddrs.h>
#include <net/if.h>
#endif

// AC lib (Auto Connect, manages the internet connection)
//
// On the console nn_ac.rpl talks to IOSU's network process (/dev/ac_main), which keeps up to 6 connection profiles
// (netconf_profile_, 0x280 bytes each), the startup id (the profile used to connect) and the compat id, and runs the
// connection test when it connects. Cemu emulates that here:
// - Profiles are kept host-side and saved in mlc01/sys/config/cemu_netprofiles.bin (Cemu's own file). Without the
//   file, profile 1 is a wired (LAN) profile with DHCP, automatic DNS and no proxy, and is the startup id.
// - The connection uses the host's network. Assigned address, mask, gateway and DNS are the host's.
// - Connecting with a profile (by id or config, as System Settings does) runs the console's connection test against
//   the real server and fails honestly if it doesn't answer like Nintendo's. The plain Connect() used by games only
//   checks that the host has a network.
// - Setting "Emulate internet connection" (default on). Off: no profiles and no cable, connecting fails.

enum class AC_STATUS : sint32
{
	FAILED = -1,
	OK = 0,
	PROCESSING = 1,
};

static_assert(TRUE == 1, "TRUE not 1");

namespace nn_ac
{
	// netconf_profile_ (layout from wut's nsysnet/netconfig.h, NetConfCfg)
	struct NCIPv4Info
	{
		uint32be mode; // 0 = DHCP, 2 = manual
		uint32be addr;
		uint32be netmask;
		uint32be nexthop; // gateway
		uint32be ns1;
		uint32be ns2;
	};
	static_assert(sizeof(NCIPv4Info) == 0x18);

	struct NCInterface
	{
		uint16be if_index;
		uint16be if_state;
		uint32be if_mtu;
		NCIPv4Info ipv4Info;
	};
	static_assert(sizeof(NCInterface) == 0x20);

	struct NCWifiPrivacy
	{
		uint16be mode;
		uint8 _pad02[2];
		uint16be aes_key_len;
		uint8 aes_key[0x40];
		uint8 _pad46[2];
	};
	static_assert(sizeof(NCWifiPrivacy) == 0x48);

	struct NCWifiData
	{
		char ssid[0x20];
		uint16be ssidlength;
		uint8 _pad22[2];
		NCWifiPrivacy privacy;
	};
	static_assert(sizeof(NCWifiData) == 0x6C);

	struct NCWifiConfig
	{
		uint16be config_method;
		uint8 _pad02[2];
		NCWifiData config;
	};
	static_assert(sizeof(NCWifiConfig) == 0x70);

	struct NCEthCfg
	{
		uint16be speed; // 10, 100
		uint16be duplex; // 1 half, 2 full
		uint16be negotiation; // 1 manual, 2 auto
		uint8 _pad06[2];
	};
	static_assert(sizeof(NCEthCfg) == 0x8);

	struct NCProxy
	{
		uint16be use_proxy;
		uint16be port;
		uint8 _unk04[2];
		uint16be auth_type;
		char host[0x80];
		char username[0x80];
		char password[0x40];
		char noproxy_hosts[0x80];
	};
	static_assert(sizeof(NCProxy) == 0x1C8);

	struct NetConfProfile
	{
		NCInterface wl0;
		NCWifiConfig wifi;
		NCInterface eth0;
		NCEthCfg ethCfg;
		NCProxy proxy;
	};
	static_assert(sizeof(NetConfProfile) == 0x280);
	static_assert(offsetof(NetConfProfile, wifi) == 0x20);
	static_assert(offsetof(NetConfProfile, eth0) == 0x90);
	static_assert(offsetof(NetConfProfile, ethCfg) == 0xB0);
	static_assert(offsetof(NetConfProfile, proxy) == 0xB8);

	enum NicType : uint32
	{
		NIC_WIFI = 0,
		NIC_ETHERNET = 1,
	};

	struct MacAddress
	{
		uint8 addr[6];
	};

	constexpr uint32 kNumProfiles = 6;
	constexpr uint32 kDefaultMtu = 1400;

	// Wii U error codes shown to the user (module 103, internet connection)
	constexpr uint32 kErrorNone = 0;
	constexpr uint32 kErrorNoNetwork = 1031101; // no LAN connection (host has no network / emulation off)
	constexpr uint32 kErrorNoConfig = 1031400; // no connection profile
	constexpr uint32 kErrorTestNoResponse = 1032004; // connection test: server did not answer
	constexpr uint32 kErrorTestBadResponse = 1032006; // connection test: answer isn't the expected one

	static nnResult ResultSuccess()
	{
		return BUILD_NN_RESULT(NN_RESULT_LEVEL_SUCCESS, NN_RESULT_MODULE_NN_AC, 0);
	}

	static nnResult ResultFailure(uint32 description)
	{
		return BUILD_NN_RESULT(NN_RESULT_LEVEL_STATUS, NN_RESULT_MODULE_NN_AC, description & 0xFFFFF);
	}

	static bool IsEmulationEnabled()
	{
		return GetConfig().emulate_internet_connection.GetValue();
	}

	// log the first calls of a function only (titles poll the status functions every frame)
	#define AC_LOG_LIMITED(limit, ...) do { static std::atomic<uint32> _logCount{0}; if (_logCount.fetch_add(1) < (limit)) cemuLog_log(LogType::Force, __VA_ARGS__); } while(0)

	/* host network */

	struct HostNetwork
	{
		bool found{false};
		uint32 ip{0};
		uint32 subnetMask{0};
		uint32 gateway{0};
		uint32 dns1{0};
		uint32 dns2{0};
	};

#if BOOST_OS_WINDOWS
	static HostNetwork _QueryHostNetwork()
	{
		HostNetwork net;
		std::vector<uint8> buffer(16 * 1024);
		ULONG bufSize = (ULONG)buffer.size();
		DWORD r = ERROR_BUFFER_OVERFLOW;
		for (uint32 i = 0; i < 6; i++)
		{
			bufSize = (ULONG)buffer.size();
			r = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_INCLUDE_GATEWAYS, nullptr, (IP_ADAPTER_ADDRESSES*)buffer.data(), &bufSize);
			if (r != ERROR_BUFFER_OVERFLOW)
				break;
			buffer.resize(std::max<size_t>(buffer.size() * 2, bufSize));
		}
		if (r != ERROR_SUCCESS)
			return net;
		for (IP_ADAPTER_ADDRESSES* adapter = (IP_ADAPTER_ADDRESSES*)buffer.data(); adapter; adapter = adapter->Next)
		{
			if (adapter->OperStatus != IfOperStatusUp)
				continue;
			if (!adapter->FirstUnicastAddress || !adapter->FirstUnicastAddress->Address.lpSockaddr || !adapter->FirstGatewayAddress)
				continue;
			SOCKADDR* sockAddr = adapter->FirstUnicastAddress->Address.lpSockaddr;
			if (sockAddr->sa_family != AF_INET)
				continue;
			ULONG mask = 0;
			if (ConvertLengthToIpv4Mask(adapter->FirstUnicastAddress->OnLinkPrefixLength, &mask) != NO_ERROR)
				mask = 0;
			net.ip = _byteswap_ulong(((sockaddr_in*)sockAddr)->sin_addr.S_un.S_addr);
			net.subnetMask = _byteswap_ulong(mask);
			for (auto* gw = adapter->FirstGatewayAddress; gw; gw = gw->Next)
			{
				if (gw->Address.lpSockaddr && gw->Address.lpSockaddr->sa_family == AF_INET)
				{
					net.gateway = _byteswap_ulong(((sockaddr_in*)gw->Address.lpSockaddr)->sin_addr.S_un.S_addr);
					break;
				}
			}
			for (auto* dns = adapter->FirstDnsServerAddress; dns; dns = dns->Next)
			{
				if (!dns->Address.lpSockaddr || dns->Address.lpSockaddr->sa_family != AF_INET)
					continue;
				uint32 v = _byteswap_ulong(((sockaddr_in*)dns->Address.lpSockaddr)->sin_addr.S_un.S_addr);
				if (net.dns1 == 0)
					net.dns1 = v;
				else
				{
					net.dns2 = v;
					break;
				}
			}
			net.found = true;
			return net;
		}
		return net;
	}
#elif BOOST_OS_LINUX
	static void _ReadLinuxGateway(const char* ifName, HostNetwork& net)
	{
		std::ifstream f("/proc/net/route");
		std::string line;
		std::getline(f, line); // header
		while (std::getline(f, line))
		{
			char iface[64]{};
			unsigned int dest = 0, gateway = 0, flags = 0;
			if (sscanf(line.c_str(), "%63s %x %x %x", iface, &dest, &gateway, &flags) != 4)
				continue;
			if (dest != 0 || gateway == 0)
				continue;
			if (net.gateway == 0 || strcmp(iface, ifName) == 0)
				net.gateway = ntohl(gateway);
			if (strcmp(iface, ifName) == 0)
				break;
		}
	}

	static void _ReadLinuxDns(HostNetwork& net)
	{
		// systemd-resolved lists the real upstream servers here, /etc/resolv.conf then only has its local stub
		for (const char* path : { "/run/systemd/resolve/resolv.conf", "/etc/resolv.conf" })
		{
			std::ifstream f(path);
			if (!f.is_open())
				continue;
			std::string line;
			while (std::getline(f, line))
			{
				char addrStr[64]{};
				if (sscanf(line.c_str(), " nameserver %63s", addrStr) != 1)
					continue;
				in_addr addr{};
				if (inet_pton(AF_INET, addrStr, &addr) != 1)
					continue;
				uint32 v = ntohl(addr.s_addr);
				if (net.dns1 == 0)
					net.dns1 = v;
				else if (net.dns2 == 0)
					net.dns2 = v;
			}
			if (net.dns1 != 0)
				return;
		}
	}

	static HostNetwork _QueryHostNetwork()
	{
		HostNetwork net;
		struct ifaddrs* ifaddr;
		if (getifaddrs(&ifaddr) == -1)
			return net;
		stdx::scope_exit _ifa([&] { freeifaddrs(ifaddr); });
		for (const struct ifaddrs* ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next)
		{
			if (ifa->ifa_addr == nullptr || ifa->ifa_addr->sa_family != AF_INET)
				continue;
			if (!(ifa->ifa_flags & IFF_UP) || !(ifa->ifa_flags & IFF_RUNNING))
				continue;
			if (ifa->ifa_flags & IFF_LOOPBACK || ifa->ifa_flags & IFF_POINTOPOINT)
				continue;
			if (boost::starts_with(ifa->ifa_name, "br-") || boost::starts_with(ifa->ifa_name, "docker") || boost::starts_with(ifa->ifa_name, "virbr") || boost::starts_with(ifa->ifa_name, "veth"))
				continue;
			net.ip = ntohl(reinterpret_cast<struct sockaddr_in*>(ifa->ifa_addr)->sin_addr.s_addr);
			if (ifa->ifa_netmask)
				net.subnetMask = ntohl(reinterpret_cast<struct sockaddr_in*>(ifa->ifa_netmask)->sin_addr.s_addr);
			_ReadLinuxGateway(ifa->ifa_name, net);
			_ReadLinuxDns(net);
			net.found = true;
			return net;
		}
		return net;
	}
#else
	static HostNetwork _QueryHostNetwork()
	{
		// not implemented: assume a working network with typical values
		HostNetwork net;
		net.found = true;
		net.ip = (192 << 24) | (168 << 16) | (0 << 8) | 100;
		net.subnetMask = 0xFFFFFF00;
		net.gateway = (192 << 24) | (168 << 16) | (0 << 8) | 1;
		net.dns1 = net.gateway;
		return net;
	}
#endif

	static HostNetwork QueryHostNetwork()
	{
		HostNetwork net = _QueryHostNetwork();
		static std::atomic<uint32> s_lastLogged{0xFFFFFFFF};
		uint32 key = net.found ? net.ip : 0;
		if (s_lastLogged.exchange(key) != key)
		{
			if (net.found)
				cemuLog_log(LogType::Force, "net: host network {}.{}.{}.{}/{}.{}.{}.{}, gateway {}.{}.{}.{}, DNS {}.{}.{}.{} {}.{}.{}.{}",
							(net.ip >> 24) & 0xFF, (net.ip >> 16) & 0xFF, (net.ip >> 8) & 0xFF, net.ip & 0xFF,
							(net.subnetMask >> 24) & 0xFF, (net.subnetMask >> 16) & 0xFF, (net.subnetMask >> 8) & 0xFF, net.subnetMask & 0xFF,
							(net.gateway >> 24) & 0xFF, (net.gateway >> 16) & 0xFF, (net.gateway >> 8) & 0xFF, net.gateway & 0xFF,
							(net.dns1 >> 24) & 0xFF, (net.dns1 >> 16) & 0xFF, (net.dns1 >> 8) & 0xFF, net.dns1 & 0xFF,
							(net.dns2 >> 24) & 0xFF, (net.dns2 >> 16) & 0xFF, (net.dns2 >> 8) & 0xFF, net.dns2 & 0xFF);
			else
				cemuLog_log(LogType::Force, "net: the host has no usable network interface");
		}
		return net;
	}

	/* profiles */

	struct ProfileStore
	{
		bool loaded{false};
		bool exists[kNumProfiles]{};
		bool valid[kNumProfiles]{};
		NetConfProfile profiles[kNumProfiles]{};
		uint32 startupId{1};
		uint32 compatId{1};
	};
	static ProfileStore s_store;
	static std::recursive_mutex s_storeMutex;

	constexpr uint32 kStoreMagic = 0x434E5046; // 'CNPF'
	constexpr uint32 kStoreVersion = 1;

	static fs::path GetStorePath()
	{
		return ActiveSettings::GetMlcPath("sys/config/cemu_netprofiles.bin");
	}

	static void MakeDefaultWiredProfile(NetConfProfile& p)
	{
		memset(&p, 0, sizeof(p));
		p.wl0.if_index = NIC_WIFI;
		p.wl0.if_state = 0;
		p.wl0.if_mtu = kDefaultMtu;
		p.eth0.if_index = NIC_ETHERNET;
		p.eth0.if_state = 1; // the interface this profile uses
		p.eth0.if_mtu = kDefaultMtu;
		p.eth0.ipv4Info.mode = 0; // DHCP, DNS automatic
		p.ethCfg.speed = 100;
		p.ethCfg.duplex = 2;
		p.ethCfg.negotiation = 2; // auto
		p.proxy.use_proxy = 0;
		p.proxy.auth_type = 0;
	}

	static void SaveStore()
	{
		std::vector<uint8> data;
		auto put32 = [&](uint32 v) { for (int i = 3; i >= 0; i--) data.push_back((uint8)(v >> (i * 8))); };
		put32(kStoreMagic);
		put32(kStoreVersion);
		put32(s_store.startupId);
		put32(s_store.compatId);
		for (uint32 i = 0; i < kNumProfiles; i++)
		{
			data.push_back(s_store.exists[i] ? 1 : 0);
			data.push_back(s_store.valid[i] ? 1 : 0);
			const uint8* raw = (const uint8*)&s_store.profiles[i]; // kept in guest (big-endian) layout
			data.insert(data.end(), raw, raw + sizeof(NetConfProfile));
		}
		fs::path path = GetStorePath();
		if (!SetupSandbox::GuardWrite(path, "connection profiles"))
			return;
		std::error_code ec;
		fs::create_directories(path.parent_path(), ec);
		if (!FileStream::WriteFileAtomic(path, data))
			cemuLog_log(LogType::Force, "net: failed to save connection profiles to {}", _pathToUtf8(path));
	}

	static void LoadStore()
	{
		if (s_store.loaded)
			return;
		s_store.loaded = true;
		fs::path path = GetStorePath();
		auto data = FileStream::LoadIntoMemory(path);
		constexpr size_t expectedSize = 16 + kNumProfiles * (2 + sizeof(NetConfProfile));
		if (data && data->size() == expectedSize)
		{
			auto get32 = [&](size_t off) { return ((uint32)(*data)[off] << 24) | ((uint32)(*data)[off + 1] << 16) | ((uint32)(*data)[off + 2] << 8) | (*data)[off + 3]; };
			if (get32(0) == kStoreMagic && get32(4) == kStoreVersion)
			{
				s_store.startupId = get32(8);
				s_store.compatId = get32(12);
				size_t off = 16;
				for (uint32 i = 0; i < kNumProfiles; i++)
				{
					s_store.exists[i] = (*data)[off] != 0;
					s_store.valid[i] = (*data)[off + 1] != 0;
					memcpy(&s_store.profiles[i], data->data() + off + 2, sizeof(NetConfProfile));
					off += 2 + sizeof(NetConfProfile);
				}
				uint32 count = 0;
				for (uint32 i = 0; i < kNumProfiles; i++)
					count += s_store.exists[i] ? 1 : 0;
				cemuLog_log(LogType::Force, "net: loaded {} connection profile(s) from cemu_netprofiles.bin, startup id {}", count, s_store.startupId);
				return;
			}
		}
		if (data)
			cemuLog_log(LogType::Force, "net: cemu_netprofiles.bin is invalid, using the default profile");
		// default: profile 1 wired, DHCP
		for (uint32 i = 0; i < kNumProfiles; i++)
		{
			s_store.exists[i] = false;
			s_store.valid[i] = false;
		}
		MakeDefaultWiredProfile(s_store.profiles[0]);
		s_store.exists[0] = true;
		s_store.valid[0] = true;
		s_store.startupId = 1;
		s_store.compatId = 1;
		cemuLog_log(LogType::Force, "net: using the default connection profile 1 (wired, DHCP, automatic DNS, no proxy)");
	}

	static bool IsValidId(uint32 id)
	{
		return id >= 1 && id <= kNumProfiles;
	}

	static bool GetProfile(uint32 id, NetConfProfile& out)
	{
		if (!IsEmulationEnabled() || !IsValidId(id))
			return false;
		std::unique_lock _l(s_storeMutex);
		LoadStore();
		if (!s_store.exists[id - 1])
			return false;
		out = s_store.profiles[id - 1];
		return true;
	}

	static uint32 GetStartupIdInternal()
	{
		std::unique_lock _l(s_storeMutex);
		LoadStore();
		return s_store.startupId;
	}

	static NicType GetProfileNic(const NetConfProfile& p)
	{
		if (p.eth0.if_state != 0)
			return NIC_ETHERNET;
		return NIC_WIFI;
	}

	/* connection */

	struct ConnectionState
	{
		std::atomic<AC_STATUS> connectStatus{AC_STATUS::OK};
		std::atomic<uint32> connectResult{0};
		std::atomic<uint32> lastErrorCode{0};
		std::atomic<bool> connected{false};
		std::atomic<bool> testRunning{false};
		std::atomic<uint32> runningConfigId{0};
	};
	static ConnectionState s_conn;

	static NetConfProfile s_runningProfile{};
	static std::mutex s_runningProfileMutex;

	// The console's connection test. IOSU fetches this page and expects HTTP 200 with "X-Organization: Nintendo"
	constexpr const char* kConnTestUrl = "http://conntest.nintendowifi.net/";

	static size_t _ConnTestHeaderCallback(char* buffer, size_t size, size_t nitems, void* userdata)
	{
		size_t len = size * nitems;
		std::string_view header(buffer, len);
		auto* found = (bool*)userdata;
		auto colon = header.find(':');
		if (colon != std::string_view::npos)
		{
			std::string name(header.substr(0, colon));
			std::string value(header.substr(colon + 1));
			boost::algorithm::trim(name);
			boost::algorithm::trim(value);
			if (boost::iequals(name, "X-Organization") && value == "Nintendo")
				*found = true;
		}
		return len;
	}

	static size_t _ConnTestWriteCallback(char*, size_t size, size_t nmemb, void*)
	{
		return size * nmemb; // body is not needed
	}

	// returns a Wii U error code, 0 on success
	static uint32 RunConnectionTest()
	{
		CURL* curl = curl_easy_init();
		if (!curl)
		{
			cemuLog_log(LogType::Force, "net: connection test: curl init failed");
			return kErrorTestNoResponse;
		}
		bool hasOrganizationHeader = false;
		curl_easy_setopt(curl, CURLOPT_URL, kConnTestUrl);
		curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
		curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 6L);
		curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
		curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
		curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, _ConnTestHeaderCallback);
		curl_easy_setopt(curl, CURLOPT_HEADERDATA, &hasOrganizationHeader);
		curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, _ConnTestWriteCallback);
		if (!GetConfig().proxy_server.GetValue().empty())
			curl_easy_setopt(curl, CURLOPT_PROXY, GetConfig().proxy_server.GetValue().c_str());
		auto startTime = std::chrono::steady_clock::now();
		CURLcode res = curl_easy_perform(curl);
		long httpCode = 0;
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
		curl_easy_cleanup(curl);
		auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count();
		uint32 errorCode;
		if (res != CURLE_OK)
			errorCode = kErrorTestNoResponse;
		else if (httpCode != 200 || !hasOrganizationHeader)
			errorCode = kErrorTestBadResponse;
		else
			errorCode = kErrorNone;
		cemuLog_log(LogType::Force, "net: connection test GET {} -> curl {} ({}), HTTP {}, X-Organization: Nintendo {}, {} ms: {}",
					kConnTestUrl, (int)res, curl_easy_strerror(res), httpCode, hasOrganizationHeader ? "present" : "missing", ms,
					errorCode == kErrorNone ? "passed" : fmt::format("failed, error {:03}-{:04}", errorCode / 10000, errorCode % 10000));
		return errorCode;
	}

	static void FinishConnect(uint32 errorCode)
	{
		s_conn.lastErrorCode = errorCode;
		if (errorCode == kErrorNone)
		{
			s_conn.connectResult = 0;
			s_conn.connected = true;
			s_conn.connectStatus = AC_STATUS::OK;
		}
		else
		{
			s_conn.connectResult = ResultFailure(errorCode % 10000);
			s_conn.connected = false;
			s_conn.connectStatus = AC_STATUS::FAILED;
		}
	}

	// checks emulation setting, profile and host network. Returns a Wii U error code, 0 if the connection can be made
	static uint32 PrepareConnect(uint32 configId, const NetConfProfile* explicitProfile, const char* caller)
	{
		if (!IsEmulationEnabled())
		{
			AC_LOG_LIMITED(8, "net: {}: emulated internet connection is off, not connected (error 103-1101)", caller);
			return kErrorNoNetwork;
		}
		NetConfProfile profile;
		if (explicitProfile)
			profile = *explicitProfile;
		else if (!GetProfile(configId, profile))
		{
			AC_LOG_LIMITED(8, "net: {}: connection profile {} doesn't exist (error 103-1400)", caller, configId);
			return kErrorNoConfig;
		}
		HostNetwork net = QueryHostNetwork();
		if (!net.found)
		{
			AC_LOG_LIMITED(8, "net: {}: the host has no network (error 103-1101)", caller);
			return kErrorNoNetwork;
		}
		{
			std::unique_lock _l(s_runningProfileMutex);
			s_runningProfile = profile;
		}
		s_conn.runningConfigId = explicitProfile ? 0 : configId;
		return kErrorNone;
	}

	// connect with a profile: runs the connection test
	static uint32 ConnectWithTestSync(uint32 configId, const NetConfProfile* explicitProfile, const char* caller)
	{
		cemuLog_log(LogType::Force, "net: {} (profile {}) - connecting and running the connection test", caller, explicitProfile ? std::string("from config") : std::to_string(configId));
		uint32 err = PrepareConnect(configId, explicitProfile, caller);
		if (err == kErrorNone)
			err = RunConnectionTest();
		FinishConnect(err);
		return err;
	}

	static void ConnectWithTestAsync(uint32 configId, const NetConfProfile* explicitProfile, const char* caller)
	{
		if (s_conn.testRunning.exchange(true))
		{
			cemuLog_log(LogType::Force, "net: {}: a connection attempt is already running", caller);
			return;
		}
		s_conn.connectStatus = AC_STATUS::PROCESSING;
		std::optional<NetConfProfile> profileCopy;
		if (explicitProfile)
			profileCopy = *explicitProfile;
		std::string callerName = caller;
		std::thread([configId, profileCopy, callerName]() {
			SetThreadName("nn_ac connect");
			ConnectWithTestSync(configId, profileCopy ? &*profileCopy : nullptr, callerName.c_str());
			s_conn.testRunning = false;
		}).detach();
	}

	// plain connect used by games (startup profile): host network only, no connection test
	static uint32 ConnectAuto(const char* caller)
	{
		uint32 err = PrepareConnect(GetStartupIdInternal(), nullptr, caller);
		AC_LOG_LIMITED(8, "net: {} (startup profile) -> {}", caller, err == kErrorNone ? std::string("connected through the host network") : fmt::format("failed, error {:03}-{:04}", err / 10000, err % 10000));
		FinishConnect(err);
		return err;
	}

	static bool IsConnectedNow()
	{
		if (!IsEmulationEnabled())
			return false;
		return QueryHostNetwork().found;
	}

	/* exports: library */

	nnResult Initialize()
	{
		return ResultSuccess();
	}

	void Finalize()
	{
	}

	/* exports: connect */

	uint32 Connect()
	{
		// Terraria expects this (or GetLastErrorCode) to return 0 on success. Splatoon freezes if this function fails?
		uint32 err = ConnectAuto("Connect()");
		return err == kErrorNone ? 0 : (uint32)ResultFailure(err % 10000);
	}

	nnResult ConnectAsync()
	{
		ConnectAuto("ConnectAsync()");
		return ResultSuccess();
	}

	nnResult ConnectWithRetry()
	{
		uint32 err = ConnectAuto("ConnectWithRetry()");
		return err == kErrorNone ? ResultSuccess() : ResultFailure(err % 10000);
	}

	nnResult ConnectById(uint32 configId)
	{
		uint32 err = ConnectWithTestSync(configId, nullptr, "Connect(id)");
		return err == kErrorNone ? ResultSuccess() : ResultFailure(err % 10000);
	}

	nnResult ConnectByConfig(NetConfProfile* cfg)
	{
		if (!cfg)
			return ResultFailure(1);
		uint32 err = ConnectWithTestSync(0, cfg, "Connect(config)");
		return err == kErrorNone ? ResultSuccess() : ResultFailure(err % 10000);
	}

	nnResult ConnectAsyncById(uint32 configId)
	{
		ConnectWithTestAsync(configId, nullptr, "ConnectAsync(id)");
		return ResultSuccess();
	}

	nnResult ConnectAsyncByConfig(NetConfProfile* cfg)
	{
		if (!cfg)
			return ResultFailure(1);
		ConnectWithTestAsync(0, cfg, "ConnectAsync(config)");
		return ResultSuccess();
	}

	nnResult Close()
	{
		cemuLog_log(LogType::Force, "net: Close()");
		s_conn.connected = false;
		return ResultSuccess();
	}

	nnResult CloseAll()
	{
		cemuLog_log(LogType::Force, "net: CloseAll()");
		s_conn.connected = false;
		return ResultSuccess();
	}

	nnResult GetCloseStatus(betype<AC_STATUS>* status)
	{
		if (status)
			*status = AC_STATUS::OK;
		return ResultSuccess();
	}

	nnResult GetCloseResult(betype<nnResult>* result)
	{
		if (result)
			*result = ResultSuccess();
		return ResultSuccess();
	}

	nnResult GetConnectStatus(betype<AC_STATUS>* status)
	{
		AC_STATUS st = s_conn.connectStatus.load();
		if (!IsEmulationEnabled() && st == AC_STATUS::OK)
			st = AC_STATUS::FAILED;
		if (status)
			*status = st;
		AC_LOG_LIMITED(4, "net: GetConnectStatus() -> {}", (sint32)st);
		return ResultSuccess();
	}

	nnResult GetStatus(betype<AC_STATUS>* status)
	{
		return GetConnectStatus(status);
	}

	nnResult GetLastErrorCode(uint32be* errorCode)
	{
		uint32 err = s_conn.lastErrorCode.load();
		if (!IsEmulationEnabled() && err == 0)
			err = kErrorNoNetwork;
		if (errorCode)
			*errorCode = err;
		AC_LOG_LIMITED(8, "net: GetLastErrorCode() -> {}", err);
		return ResultSuccess();
	}

	nnResult GetLastDetailedErrorCode(uint32be* errorCode, uint32be* detailedCode)
	{
		uint32 err = s_conn.lastErrorCode.load();
		if (!IsEmulationEnabled() && err == 0)
			err = kErrorNoNetwork;
		if (errorCode)
			*errorCode = err;
		if (detailedCode)
			*detailedCode = 0;
		return ResultSuccess();
	}

	nnResult GetConnectResult(betype<nnResult>* connectResult)
	{
		nnResult r = s_conn.connectResult.load();
		if (!IsEmulationEnabled() && r == 0)
			r = ResultFailure(kErrorNoNetwork % 10000);
		if (connectResult)
			*connectResult = r;
		AC_LOG_LIMITED(8, "net: GetConnectResult() -> 0x{:08x}", r);
		return ResultSuccess();
	}

	nnResult IsApplicationConnected(uint8be* connected)
	{
		if (connected)
			*connected = IsConnectedNow() ? TRUE : FALSE;
		return ResultSuccess();
	}

	nnResult IsApplicationConnectedWithType(uint8be* connected, uint32be* typeOut)
	{
		if (typeOut)
			*typeOut = NIC_ETHERNET;
		return IsApplicationConnected(connected);
	}

	nnResult IsSystemConnected(uint8be* connected, uint32be* typeOut)
	{
		bool c = IsConnectedNow();
		AC_LOG_LIMITED(4, "net: IsSystemConnected() -> {}", c);
		if (connected)
			*connected = c ? TRUE : FALSE;
		if (typeOut)
			*typeOut = NIC_ETHERNET;
		return ResultSuccess();
	}

	nnResult IsConnected(uint8be* connected, uint32be* typeOut)
	{
		return IsSystemConnected(connected, typeOut);
	}

	nnResult IsKeepingConnect(uint8be* keeping)
	{
		if (keeping)
			*keeping = (IsConnectedNow() && s_conn.connected) ? TRUE : FALSE;
		return ResultSuccess();
	}

	nnResult IsAnyKeepingConnect(uint8be* keeping)
	{
		return IsKeepingConnect(keeping);
	}

	nnResult IsReadyToConnect(uint8be* ready)
	{
		bool r = IsEmulationEnabled();
		if (r)
		{
			NetConfProfile p;
			r = GetProfile(GetStartupIdInternal(), p);
		}
		AC_LOG_LIMITED(4, "net: IsReadyToConnect() -> {}", r);
		if (ready)
			*ready = r ? TRUE : FALSE;
		return ResultSuccess();
	}

	nnResult IsAutoConnectionFatallyFailed(betype<nnResult>* result)
	{
		return ResultSuccess();
	}

	/* exports: assigned addresses (the host's) */

	static nnResult _ReturnHostValue(uint32be* out, uint32 HostNetwork::* member, const char* name)
	{
		if (!IsEmulationEnabled())
		{
			if (out)
				*out = 0;
			return ResultFailure(kErrorNoNetwork % 10000);
		}
		HostNetwork net = QueryHostNetwork();
		if (out)
			*out = net.found ? net.*member : 0;
		return net.found ? ResultSuccess() : ResultFailure(kErrorNoNetwork % 10000);
	}

	nnResult GetAssignedAddress(uint32be* out) { return _ReturnHostValue(out, &HostNetwork::ip, "GetAssignedAddress"); }
	nnResult GetAssignedSubnet(uint32be* out) { return _ReturnHostValue(out, &HostNetwork::subnetMask, "GetAssignedSubnet"); }
	nnResult GetAssignedGateway(uint32be* out) { return _ReturnHostValue(out, &HostNetwork::gateway, "GetAssignedGateway"); }
	nnResult GetAssignedPreferedDns(uint32be* out) { return _ReturnHostValue(out, &HostNetwork::dns1, "GetAssignedPreferedDns"); }
	nnResult GetAssignedAlternativeDns(uint32be* out) { return _ReturnHostValue(out, &HostNetwork::dns2, "GetAssignedAlternativeDns"); }

	static void _FillMac(MacAddress* mac, NicType nic)
	{
		// fixed address in Nintendo's range, the host's own address is not passed to the guest
		const uint8 addr[6] = { 0x40, 0xD2, 0x8A, 0xCE, 0x40, (uint8)(0x01 + (uint8)nic) };
		memcpy(mac->addr, addr, 6);
	}

	nnResult GetMacAddress(MacAddress* mac)
	{
		if (mac)
			_FillMac(mac, NIC_ETHERNET);
		return ResultSuccess();
	}

	nnResult GetMacAddressByNic(uint32 nic, MacAddress* mac)
	{
		if (mac)
			_FillMac(mac, nic == NIC_WIFI ? NIC_WIFI : NIC_ETHERNET);
		return ResultSuccess();
	}

	nnResult GetSettingNic(uint32be* nicOut)
	{
		NetConfProfile p;
		NicType nic = NIC_ETHERNET;
		if (GetProfile(GetStartupIdInternal(), p))
			nic = GetProfileNic(p);
		if (nicOut)
			*nicOut = nic;
		return ResultSuccess();
	}

	/* exports: profiles */

	nnResult IsConfigExisting(uint32 configId, uint8be* existing)
	{
		NetConfProfile p;
		bool exists = GetProfile(configId, p);
		AC_LOG_LIMITED(24, "net: IsConfigExisting({}) -> {}", configId, exists);
		if (existing)
			*existing = exists ? TRUE : FALSE;
		return ResultSuccess();
	}

	nnResult ReadConfig(uint32 configId, NetConfProfile* cfg)
	{
		NetConfProfile p;
		bool exists = GetProfile(configId, p);
		AC_LOG_LIMITED(24, "net: ReadConfig({}) -> {}", configId, exists ? "ok" : "no such profile");
		if (!cfg)
			return ResultFailure(1);
		if (!exists)
		{
			memset(cfg, 0, sizeof(NetConfProfile));
			return ResultFailure(kErrorNoConfig % 10000);
		}
		*cfg = p;
		return ResultSuccess();
	}

	nnResult WriteConfig(uint32 configId, NetConfProfile* cfg)
	{
		if (!IsValidId(configId) || !cfg)
			return ResultFailure(1);
		if (!IsEmulationEnabled())
		{
			cemuLog_log(LogType::Force, "net: WriteConfig({}) ignored, emulated internet connection is off", configId);
			return ResultFailure(kErrorNoNetwork % 10000);
		}
		std::unique_lock _l(s_storeMutex);
		LoadStore();
		s_store.profiles[configId - 1] = *cfg;
		s_store.exists[configId - 1] = true;
		SaveStore();
		cemuLog_log(LogType::Force, "net: WriteConfig({}) saved ({}, IPv4 mode {}, proxy {})", configId,
					GetProfileNic(*cfg) == NIC_ETHERNET ? "wired" : "wireless",
					(uint32)(GetProfileNic(*cfg) == NIC_ETHERNET ? cfg->eth0.ipv4Info.mode : cfg->wl0.ipv4Info.mode), (uint32)cfg->proxy.use_proxy);
		return ResultSuccess();
	}

	nnResult StoreConfig(uint32 configId)
	{
		cemuLog_log(LogType::Force, "net: StoreConfig({})", configId);
		std::unique_lock _l(s_storeMutex);
		LoadStore();
		SaveStore();
		return ResultSuccess();
	}

	nnResult DeleteConfig(uint32 configId)
	{
		if (!IsValidId(configId))
			return ResultFailure(1);
		if (!IsEmulationEnabled())
			return ResultFailure(kErrorNoNetwork % 10000);
		std::unique_lock _l(s_storeMutex);
		LoadStore();
		s_store.exists[configId - 1] = false;
		s_store.valid[configId - 1] = false;
		memset(&s_store.profiles[configId - 1], 0, sizeof(NetConfProfile));
		SaveStore();
		cemuLog_log(LogType::Force, "net: DeleteConfig({})", configId);
		return ResultSuccess();
	}

	nnResult ClearConfig(NetConfProfile* cfg)
	{
		if (cfg)
			MakeDefaultWiredProfile(*cfg);
		return ResultSuccess();
	}

	nnResult ClearConfigCache()
	{
		return ResultSuccess();
	}

	nnResult GetStartupId(uint32be* configId)
	{
		uint32 id = GetStartupIdInternal();
		AC_LOG_LIMITED(8, "net: GetStartupId() -> {}", id);
		if (configId)
			*configId = id;
		return ResultSuccess();
	}

	nnResult SetStartupId(uint32 configId)
	{
		cemuLog_log(LogType::Force, "net: SetStartupId({})", configId);
		if (!IsValidId(configId))
			return ResultFailure(1);
		std::unique_lock _l(s_storeMutex);
		LoadStore();
		s_store.startupId = configId;
		SaveStore();
		return ResultSuccess();
	}

	nnResult GetCompatId(uint32be* configId)
	{
		std::unique_lock _l(s_storeMutex);
		LoadStore();
		if (configId)
			*configId = s_store.compatId;
		return ResultSuccess();
	}

	nnResult SetCompatId(uint32 configId)
	{
		cemuLog_log(LogType::Force, "net: SetCompatId({})", configId);
		if (!IsValidId(configId))
			return ResultFailure(1);
		std::unique_lock _l(s_storeMutex);
		LoadStore();
		s_store.compatId = configId;
		SaveStore();
		return ResultSuccess();
	}

	nnResult GetValidFlag(uint32 configId, uint8be* valid)
	{
		bool v = false;
		if (IsEmulationEnabled() && IsValidId(configId))
		{
			std::unique_lock _l(s_storeMutex);
			LoadStore();
			v = s_store.exists[configId - 1] && s_store.valid[configId - 1];
		}
		AC_LOG_LIMITED(12, "net: GetValidFlag({}) -> {}", configId, v);
		if (valid)
			*valid = v ? TRUE : FALSE;
		return ResultSuccess();
	}

	nnResult SetValidFlag(uint32 configId, bool valid)
	{
		cemuLog_log(LogType::Force, "net: SetValidFlag({}, {})", configId, valid);
		if (!IsValidId(configId))
			return ResultFailure(1);
		std::unique_lock _l(s_storeMutex);
		LoadStore();
		s_store.valid[configId - 1] = valid;
		SaveStore();
		return ResultSuccess();
	}

	nnResult GetRunningConfig(NetConfProfile* cfg)
	{
		if (!cfg)
			return ResultFailure(1);
		NetConfProfile p;
		{
			std::unique_lock _l(s_runningProfileMutex);
			p = s_runningProfile;
		}
		if (p.eth0.if_state == 0 && p.wl0.if_state == 0)
		{
			if (!GetProfile(GetStartupIdInternal(), p))
				MakeDefaultWiredProfile(p);
		}
		// fill in what DHCP assigned
		HostNetwork net = QueryHostNetwork();
		NCInterface& itf = GetProfileNic(p) == NIC_ETHERNET ? p.eth0 : p.wl0;
		if (net.found && itf.ipv4Info.mode == 0)
		{
			itf.ipv4Info.addr = net.ip;
			itf.ipv4Info.netmask = net.subnetMask;
			itf.ipv4Info.nexthop = net.gateway;
			itf.ipv4Info.ns1 = net.dns1;
			itf.ipv4Info.ns2 = net.dns2;
		}
		*cfg = p;
		AC_LOG_LIMITED(8, "net: GetRunningConfig()");
		return ResultSuccess();
	}

	/* exports: profile accessors (fields of a netconf_profile_) */

	static NCInterface& _ActiveItf(NetConfProfile* cfg)
	{
		return GetProfileNic(*cfg) == NIC_ETHERNET ? cfg->eth0 : cfg->wl0;
	}

	uint32 GetNetworkInterface(NetConfProfile* cfg) { return cfg ? (uint32)GetProfileNic(*cfg) : 0; }
	uint32 GetAddressObtainMode(NetConfProfile* cfg) { return cfg ? (uint32)_ActiveItf(cfg).ipv4Info.mode : 0; }
	uint32 GetMtu(NetConfProfile* cfg) { return cfg ? (uint32)_ActiveItf(cfg).if_mtu : kDefaultMtu; }
	uint32 GetEthernetSpeed(NetConfProfile* cfg) { return cfg ? (uint32)cfg->ethCfg.speed : 0; }
	uint32 GetEthernetCommunicationMethod(NetConfProfile* cfg) { return cfg ? (uint32)cfg->ethCfg.duplex : 0; }
	uint32 GetEthernetAutoNegotiation(NetConfProfile* cfg) { return cfg ? (uint32)cfg->ethCfg.negotiation : 0; }
	uint32 GetWifiConfigureMethod(NetConfProfile* cfg) { return cfg ? (uint32)cfg->wifi.config_method : 0; }
	uint32 GetPrivacyMode(NetConfProfile* cfg) { return cfg ? (uint32)cfg->wifi.config.privacy.mode : 0; }
	uint32 GetProxyUse(NetConfProfile* cfg) { return cfg ? (uint32)cfg->proxy.use_proxy : 0; }
	uint32 GetProxyPort(NetConfProfile* cfg) { return cfg ? (uint32)cfg->proxy.port : 0; }
	uint32 GetProxyAuthType(NetConfProfile* cfg) { return cfg ? (uint32)cfg->proxy.auth_type : 0; }
	char* GetProxyHostName(NetConfProfile* cfg) { return cfg ? cfg->proxy.host : nullptr; }
	char* GetProxyUserName(NetConfProfile* cfg) { return cfg ? cfg->proxy.username : nullptr; }
	char* GetProxyPassword(NetConfProfile* cfg) { return cfg ? cfg->proxy.password : nullptr; }
	char* GetProxyNoproxyHosts(NetConfProfile* cfg) { return cfg ? cfg->proxy.noproxy_hosts : nullptr; }

	char* GetSsid(NetConfProfile* cfg, uint32be* lengthOut)
	{
		if (!cfg)
			return nullptr;
		if (lengthOut)
			*lengthOut = (uint32)cfg->wifi.config.ssidlength;
		return cfg->wifi.config.ssid;
	}

	static void _SetActiveNic(NetConfProfile* cfg, uint32 nic)
	{
		cfg->eth0.if_index = NIC_ETHERNET;
		cfg->wl0.if_index = NIC_WIFI;
		cfg->eth0.if_state = nic == NIC_ETHERNET ? 1 : 0;
		cfg->wl0.if_state = nic == NIC_ETHERNET ? 0 : 1;
		if (cfg->eth0.if_mtu == 0)
			cfg->eth0.if_mtu = kDefaultMtu;
		if (cfg->wl0.if_mtu == 0)
			cfg->wl0.if_mtu = kDefaultMtu;
	}

	nnResult SetNetworkInterface(NetConfProfile* cfg, uint16 nic) { if (cfg) _SetActiveNic(cfg, nic); return ResultSuccess(); }
	nnResult SetAddressObtainMode(NetConfProfile* cfg, uint32 mode) { if (cfg) _ActiveItf(cfg).ipv4Info.mode = mode; return ResultSuccess(); }
	nnResult SetMtu(NetConfProfile* cfg, uint32 mtu) { if (cfg) _ActiveItf(cfg).if_mtu = mtu; return ResultSuccess(); }
	nnResult SetEthernetSpeed(NetConfProfile* cfg, uint16 v) { if (cfg) cfg->ethCfg.speed = v; return ResultSuccess(); }
	nnResult SetEthernetCommunicationMethod(NetConfProfile* cfg, uint16 v) { if (cfg) cfg->ethCfg.duplex = v; return ResultSuccess(); }
	nnResult SetEthernetAutoNegotiation(NetConfProfile* cfg, uint16 v) { if (cfg) cfg->ethCfg.negotiation = v; return ResultSuccess(); }
	nnResult SetWifiConfigureMethod(NetConfProfile* cfg, uint16 v) { if (cfg) cfg->wifi.config_method = v; return ResultSuccess(); }
	nnResult SetPrivacyMode(NetConfProfile* cfg, uint16 v) { if (cfg) cfg->wifi.config.privacy.mode = v; return ResultSuccess(); }
	nnResult SetProxyUse(NetConfProfile* cfg, uint16 v) { if (cfg) cfg->proxy.use_proxy = v; return ResultSuccess(); }
	nnResult SetProxyPort(NetConfProfile* cfg, uint16 v) { if (cfg) cfg->proxy.port = v; return ResultSuccess(); }
	nnResult SetProxyAuthType(NetConfProfile* cfg, uint32 v) { if (cfg) cfg->proxy.auth_type = (uint16)v; return ResultSuccess(); }

	static void _CopyString(char* dst, size_t dstSize, const char* src)
	{
		memset(dst, 0, dstSize);
		if (src)
			strncpy(dst, src, dstSize - 1);
	}

	nnResult SetProxyHostName(NetConfProfile* cfg, const char* s) { if (cfg) _CopyString(cfg->proxy.host, sizeof(cfg->proxy.host), s); return ResultSuccess(); }
	nnResult SetProxyUserName(NetConfProfile* cfg, const char* s) { if (cfg) _CopyString(cfg->proxy.username, 0x20, s); return ResultSuccess(); }
	nnResult SetProxyPassword(NetConfProfile* cfg, const char* s) { if (cfg) _CopyString(cfg->proxy.password, 0x20, s); return ResultSuccess(); }
	nnResult SetProxyNoproxyHosts(NetConfProfile* cfg, const char* s) { if (cfg) _CopyString(cfg->proxy.noproxy_hosts, sizeof(cfg->proxy.noproxy_hosts), s); return ResultSuccess(); }

	nnResult SetSsid(NetConfProfile* cfg, const char* s)
	{
		if (!cfg)
			return ResultSuccess();
		memset(cfg->wifi.config.ssid, 0, sizeof(cfg->wifi.config.ssid));
		size_t len = s ? std::min<size_t>(strlen(s), sizeof(cfg->wifi.config.ssid)) : 0;
		if (len)
			memcpy(cfg->wifi.config.ssid, s, len);
		cfg->wifi.config.ssidlength = (uint16)len;
		return ResultSuccess();
	}

	static uint32 _ParseIPv4(const char* s)
	{
		in_addr addr{};
		if (!s || inet_pton(AF_INET, s, &addr) != 1)
			return 0;
		return ntohl(addr.s_addr);
	}

	nnResult SetDeviceIpAddress(NetConfProfile* cfg, const char* s) { if (cfg) _ActiveItf(cfg).ipv4Info.addr = _ParseIPv4(s); return ResultSuccess(); }
	nnResult SetSubnetMask(NetConfProfile* cfg, const char* s) { if (cfg) _ActiveItf(cfg).ipv4Info.netmask = _ParseIPv4(s); return ResultSuccess(); }
	nnResult SetDefaultGateway(NetConfProfile* cfg, const char* s) { if (cfg) _ActiveItf(cfg).ipv4Info.nexthop = _ParseIPv4(s); return ResultSuccess(); }
	nnResult SetPrimaryDnsServer(NetConfProfile* cfg, const char* s) { if (cfg) _ActiveItf(cfg).ipv4Info.ns1 = _ParseIPv4(s); return ResultSuccess(); }
	nnResult SetAlternativeDnsServer(NetConfProfile* cfg, const char* s) { if (cfg) _ActiveItf(cfg).ipv4Info.ns2 = _ParseIPv4(s); return ResultSuccess(); }

	/* C API wrappers */

	nnResult ACInitialize() { return Initialize(); }
	void ACFinalize() { Finalize(); }
	bool ACIsSuccess(betype<nnResult>* r) { return NN_RESULT_IS_SUCCESS(*r) ? 1 : 0; }
	bool ACIsFailure(betype<nnResult>* r) { return NN_RESULT_IS_FAILURE(*r) ? 1 : 0; }
	nnResult ACGetConnectStatus(betype<AC_STATUS>* s) { return GetConnectStatus(s); }
	nnResult ACGetStatus(betype<AC_STATUS>* s) { return GetStatus(s); }
	nnResult ACConnect() { uint32 r = Connect(); return r; }
	nnResult ACConnectAsync() { return ConnectAsync(); }
	nnResult ACConnectWithConfigId(uint32 id) { return ConnectById(id); }
	nnResult ACConnectWithConfigIdAsync(uint32 id) { return ConnectAsyncById(id); }
	nnResult ACConnectWithConfig(NetConfProfile* cfg) { return ConnectByConfig(cfg); }
	nnResult ACConnectWithConfigAsync(NetConfProfile* cfg) { return ConnectAsyncByConfig(cfg); }
	nnResult ACClose() { return Close(); }
	nnResult ACCloseAll() { return CloseAll(); }
	nnResult ACGetConnectResult(betype<nnResult>* r) { return GetConnectResult(r); }
	nnResult ACGetLastErrorCode(uint32be* e) { return GetLastErrorCode(e); }
	nnResult ACGetLastDetailedErrorCode(uint32be* e, uint32be* d) { return GetLastDetailedErrorCode(e, d); }
	nnResult ACIsApplicationConnected(uint32be* connectedU32)
	{
		uint8be connected = 0;
		nnResult r = IsApplicationConnected(&connected);
		*connectedU32 = connected; // convert to uint32
		return r;
	}
	nnResult ACIsConfigExisting(uint32 id, uint32be* existingU32)
	{
		uint8be e = 0;
		nnResult r = IsConfigExisting(id, &e);
		if (existingU32)
			*existingU32 = e;
		return r;
	}
	nnResult ACReadConfig(uint32 id, NetConfProfile* cfg) { return ReadConfig(id, cfg); }
	nnResult ACWriteConfig(uint32 id, NetConfProfile* cfg) { return WriteConfig(id, cfg); }
	nnResult ACDeleteConfig(uint32 id) { return DeleteConfig(id); }
	nnResult ACStoreConfig(uint32 id) { return StoreConfig(id); }
	nnResult ACGetStartupId(uint32be* id) { return GetStartupId(id); }
	nnResult ACSetStartupId(uint32 id) { return SetStartupId(id); }
	nnResult ACGetRunningConfig(NetConfProfile* cfg) { return GetRunningConfig(cfg); }
	nnResult ACGetAssignedAddress(uint32be* out) { return GetAssignedAddress(out); }
	nnResult ACGetAssignedSubnet(uint32be* out) { return GetAssignedSubnet(out); }
	nnResult ACGetAssignedGateway(uint32be* out) { return GetAssignedGateway(out); }
	nnResult ACGetAssignedPreferedDns(uint32be* out) { return GetAssignedPreferedDns(out); }
	nnResult ACGetAssignedAlternativeDns(uint32be* out) { return GetAssignedAlternativeDns(out); }

	void load()
	{
		cafeExportRegisterFunc(Initialize, "nn_ac", "Initialize__Q2_2nn2acFv", LogType::Placeholder);
		cafeExportRegisterFunc(Finalize, "nn_ac", "Finalize__Q2_2nn2acFv", LogType::Placeholder);

		cafeExportRegisterFunc(Connect, "nn_ac", "Connect__Q2_2nn2acFv", LogType::Placeholder);
		cafeExportRegisterFunc(ConnectAsync, "nn_ac", "ConnectAsync__Q2_2nn2acFv", LogType::Placeholder);
		cafeExportRegisterFunc(ConnectWithRetry, "nn_ac", "ConnectWithRetry__Q2_2nn2acFv", LogType::Placeholder);
		cafeExportRegisterFunc(ConnectById, "nn_ac", "Connect__Q2_2nn2acFQ3_2nn2ac11ConfigIdNum", LogType::Placeholder);
		cafeExportRegisterFunc(ConnectByConfig, "nn_ac", "Connect__Q2_2nn2acFPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(ConnectAsyncById, "nn_ac", "ConnectAsync__Q2_2nn2acFQ3_2nn2ac11ConfigIdNum", LogType::Placeholder);
		cafeExportRegisterFunc(ConnectAsyncByConfig, "nn_ac", "ConnectAsync__Q2_2nn2acFPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(Close, "nn_ac", "Close__Q2_2nn2acFv", LogType::Placeholder);
		cafeExportRegisterFunc(CloseAll, "nn_ac", "CloseAll__Q2_2nn2acFv", LogType::Placeholder);
		cafeExportRegisterFunc(GetCloseStatus, "nn_ac", "GetCloseStatus__Q2_2nn2acFPQ3_2nn2ac6Status", LogType::Placeholder);
		cafeExportRegisterFunc(GetCloseResult, "nn_ac", "GetCloseResult__Q2_2nn2acFPQ2_2nn6Result", LogType::Placeholder);

		cafeExportRegisterFunc(GetConnectResult, "nn_ac", "GetConnectResult__Q2_2nn2acFPQ2_2nn6Result", LogType::Placeholder);
		cafeExportRegisterFunc(GetLastErrorCode, "nn_ac", "GetLastErrorCode__Q2_2nn2acFPUi", LogType::Placeholder);
		cafeExportRegisterFunc(GetLastDetailedErrorCode, "nn_ac", "GetLastDetailedErrorCode__Q2_2nn2acFPUiT1", LogType::Placeholder);
		cafeExportRegisterFunc(GetConnectStatus, "nn_ac", "GetConnectStatus__Q2_2nn2acFPQ3_2nn2ac6Status", LogType::Placeholder);
		cafeExportRegisterFunc(GetStatus, "nn_ac", "GetStatus__Q2_2nn2acFPQ3_2nn2ac6Status", LogType::Placeholder);
		cafeExportRegisterFunc(IsApplicationConnected, "nn_ac", "IsApplicationConnected__Q2_2nn2acFPb", LogType::Placeholder);
		cafeExportRegisterFunc(IsApplicationConnectedWithType, "nn_ac", "IsApplicationConnected__Q2_2nn2acFPbPQ3_2nn2ac6ApType", LogType::Placeholder);
		cafeExportRegisterFunc(IsApplicationConnectedWithType, "nn_ac", "IsApplicationConnected__Q2_2nn2acFPbPQ3_2nn2ac7NicType", LogType::Placeholder);
		cafeExportRegisterFunc(IsSystemConnected, "nn_ac", "IsSystemConnected__Q2_2nn2acFPbPQ3_2nn2ac6ApType", LogType::Placeholder);
		cafeExportRegisterFunc(IsSystemConnected, "nn_ac", "IsSystemConnected__Q2_2nn2acFPbPQ3_2nn2ac7NicType", LogType::Placeholder);
		cafeExportRegisterFunc(IsConnected, "nn_ac", "IsConnected__Q2_2nn2acFPbPQ3_2nn2ac6ApType", LogType::Placeholder);
		cafeExportRegisterFunc(IsConnected, "nn_ac", "IsConnected__Q2_2nn2acFPbPQ3_2nn2ac7NicType", LogType::Placeholder);
		cafeExportRegisterFunc(IsKeepingConnect, "nn_ac", "IsKeepingConnect__Q2_2nn2acFPb", LogType::Placeholder);
		cafeExportRegisterFunc(IsAnyKeepingConnect, "nn_ac", "IsAnyKeepingConnect__Q2_2nn2acFPb", LogType::Placeholder);
		cafeExportRegisterFunc(IsReadyToConnect, "nn_ac", "IsReadyToConnect__Q2_2nn2acFPb", LogType::Placeholder);
		cafeExportRegisterFunc(IsAutoConnectionFatallyFailed, "nn_ac", "IsAutoConnectionFatallyFailed__Q2_2nn2acFQ2_2nn6Result", LogType::Placeholder);

		cafeExportRegisterFunc(GetAssignedAddress, "nn_ac", "GetAssignedAddress__Q2_2nn2acFPUl", LogType::Placeholder);
		cafeExportRegisterFunc(GetAssignedSubnet, "nn_ac", "GetAssignedSubnet__Q2_2nn2acFPUl", LogType::Placeholder);
		cafeExportRegisterFunc(GetAssignedGateway, "nn_ac", "GetAssignedGateway__Q2_2nn2acFPUl", LogType::Placeholder);
		cafeExportRegisterFunc(GetAssignedPreferedDns, "nn_ac", "GetAssignedPreferedDns__Q2_2nn2acFPUl", LogType::Placeholder);
		cafeExportRegisterFunc(GetAssignedAlternativeDns, "nn_ac", "GetAssignedAlternativeDns__Q2_2nn2acFPUl", LogType::Placeholder);
		cafeExportRegisterFunc(GetMacAddress, "nn_ac", "GetMacAddress__Q2_2nn2acFPQ3_2nn2ac10MacAddress", LogType::Placeholder);
		cafeExportRegisterFunc(GetMacAddressByNic, "nn_ac", "GetMacAddress__Q2_2nn2acFQ3_2nn2ac7NicTypePQ3_2nn2ac10MacAddress", LogType::Placeholder);
		cafeExportRegisterFunc(GetSettingNic, "nn_ac", "GetSettingNic__Q2_2nn2acFPQ3_2nn2ac7NicType", LogType::Placeholder);

		cafeExportRegisterFunc(IsConfigExisting, "nn_ac", "IsConfigExisting__Q2_2nn2acFQ3_2nn2ac11ConfigIdNumPb", LogType::Placeholder);
		cafeExportRegisterFunc(ReadConfig, "nn_ac", "ReadConfig__Q2_2nn2acFQ3_2nn2ac11ConfigIdNumP16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(WriteConfig, "nn_ac", "WriteConfig__Q2_2nn2acFQ3_2nn2ac11ConfigIdNumPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(StoreConfig, "nn_ac", "StoreConfig__Q2_2nn2acFQ3_2nn2ac11ConfigIdNum", LogType::Placeholder);
		cafeExportRegisterFunc(DeleteConfig, "nn_ac", "DeleteConfig__Q2_2nn2acFQ3_2nn2ac11ConfigIdNum", LogType::Placeholder);
		cafeExportRegisterFunc(ClearConfig, "nn_ac", "ClearConfig__Q2_2nn2acFP16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(ClearConfigCache, "nn_ac", "ClearConfigCache__Q2_2nn2acFv", LogType::Placeholder);
		cafeExportRegisterFunc(GetStartupId, "nn_ac", "GetStartupId__Q2_2nn2acFPQ3_2nn2ac11ConfigIdNum", LogType::Placeholder);
		cafeExportRegisterFunc(SetStartupId, "nn_ac", "SetStartupId__Q2_2nn2acFQ3_2nn2ac11ConfigIdNum", LogType::Placeholder);
		cafeExportRegisterFunc(GetCompatId, "nn_ac", "GetCompatId__Q2_2nn2acFPQ3_2nn2ac11ConfigIdNum", LogType::Placeholder);
		cafeExportRegisterFunc(SetCompatId, "nn_ac", "SetCompatId__Q2_2nn2acFQ3_2nn2ac11ConfigIdNum", LogType::Placeholder);
		cafeExportRegisterFunc(GetValidFlag, "nn_ac", "GetValidFlag__Q2_2nn2acFQ3_2nn2ac11ConfigIdNumPb", LogType::Placeholder);
		cafeExportRegisterFunc(SetValidFlag, "nn_ac", "SetValidFlag__Q2_2nn2acFQ3_2nn2ac11ConfigIdNumb", LogType::Placeholder);
		cafeExportRegisterFunc(GetRunningConfig, "nn_ac", "GetRunningConfig__Q2_2nn2acFP16netconf_profile_", LogType::Placeholder);

		cafeExportRegisterFunc(GetNetworkInterface, "nn_ac", "GetNetworkInterface__Q2_2nn2acFPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(GetAddressObtainMode, "nn_ac", "GetAddressObtainMode__Q2_2nn2acFPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(GetMtu, "nn_ac", "GetMtu__Q2_2nn2acFPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(GetEthernetSpeed, "nn_ac", "GetEthernetSpeed__Q2_2nn2acFPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(GetEthernetCommunicationMethod, "nn_ac", "GetEthernetCommunicationMethod__Q2_2nn2acFPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(GetEthernetAutoNegotiation, "nn_ac", "GetEthernetAutoNegotiation__Q2_2nn2acFPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(GetWifiConfigureMethod, "nn_ac", "GetWifiConfigureMethod__Q2_2nn2acFPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(GetPrivacyMode, "nn_ac", "GetPrivacyMode__Q2_2nn2acFPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(GetProxyUse, "nn_ac", "GetProxyUse__Q2_2nn2acFPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(GetProxyPort, "nn_ac", "GetProxyPort__Q2_2nn2acFPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(GetProxyAuthType, "nn_ac", "GetProxyAuthType__Q2_2nn2acFPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(GetProxyHostName, "nn_ac", "GetProxyHostName__Q2_2nn2acFPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(GetProxyUserName, "nn_ac", "GetProxyUserName__Q2_2nn2acFPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(GetProxyPassword, "nn_ac", "GetProxyPassword__Q2_2nn2acFPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(GetProxyNoproxyHosts, "nn_ac", "GetProxyNoproxyHosts__Q2_2nn2acFPC16netconf_profile_", LogType::Placeholder);
		cafeExportRegisterFunc(GetSsid, "nn_ac", "GetSsid__Q2_2nn2acFPC16netconf_profile_Pi", LogType::Placeholder);

		cafeExportRegisterFunc(SetNetworkInterface, "nn_ac", "SetNetworkInterface__Q2_2nn2acFP16netconf_profile_Us", LogType::Placeholder);
		cafeExportRegisterFunc(SetAddressObtainMode, "nn_ac", "SetAddressObtainMode__Q2_2nn2acFP16netconf_profile_Ui", LogType::Placeholder);
		cafeExportRegisterFunc(SetMtu, "nn_ac", "SetMtu__Q2_2nn2acFP16netconf_profile_Ui", LogType::Placeholder);
		cafeExportRegisterFunc(SetEthernetSpeed, "nn_ac", "SetEthernetSpeed__Q2_2nn2acFP16netconf_profile_Us", LogType::Placeholder);
		cafeExportRegisterFunc(SetEthernetCommunicationMethod, "nn_ac", "SetEthernetCommunicationMethod__Q2_2nn2acFP16netconf_profile_Us", LogType::Placeholder);
		cafeExportRegisterFunc(SetEthernetAutoNegotiation, "nn_ac", "SetEthernetAutoNegotiation__Q2_2nn2acFP16netconf_profile_Us", LogType::Placeholder);
		cafeExportRegisterFunc(SetWifiConfigureMethod, "nn_ac", "SetWifiConfigureMethod__Q2_2nn2acFP16netconf_profile_Us", LogType::Placeholder);
		cafeExportRegisterFunc(SetPrivacyMode, "nn_ac", "SetPrivacyMode__Q2_2nn2acFP16netconf_profile_Us", LogType::Placeholder);
		cafeExportRegisterFunc(SetProxyUse, "nn_ac", "SetProxyUse__Q2_2nn2acFP16netconf_profile_Us", LogType::Placeholder);
		cafeExportRegisterFunc(SetProxyPort, "nn_ac", "SetProxyPort__Q2_2nn2acFP16netconf_profile_Us", LogType::Placeholder);
		cafeExportRegisterFunc(SetProxyAuthType, "nn_ac", "SetProxyAuthType__Q2_2nn2acFP16netconf_profile_Ui", LogType::Placeholder);
		cafeExportRegisterFunc(SetProxyHostName, "nn_ac", "SetProxyHostName__Q2_2nn2acFP16netconf_profile_PCc", LogType::Placeholder);
		cafeExportRegisterFunc(SetProxyUserName, "nn_ac", "SetProxyUserName__Q2_2nn2acFP16netconf_profile_PCc", LogType::Placeholder);
		cafeExportRegisterFunc(SetProxyPassword, "nn_ac", "SetProxyPassword__Q2_2nn2acFP16netconf_profile_PCc", LogType::Placeholder);
		cafeExportRegisterFunc(SetProxyNoproxyHosts, "nn_ac", "SetProxyNoproxyHosts__Q2_2nn2acFP16netconf_profile_PCc", LogType::Placeholder);
		cafeExportRegisterFunc(SetSsid, "nn_ac", "SetSsid__Q2_2nn2acFP16netconf_profile_PCc", LogType::Placeholder);
		cafeExportRegisterFunc(SetDeviceIpAddress, "nn_ac", "SetDeviceIpAddress__Q2_2nn2acFP16netconf_profile_PCc", LogType::Placeholder);
		cafeExportRegisterFunc(SetSubnetMask, "nn_ac", "SetSubnetMask__Q2_2nn2acFP16netconf_profile_PCc", LogType::Placeholder);
		cafeExportRegisterFunc(SetDefaultGateway, "nn_ac", "SetDefaultGateway__Q2_2nn2acFP16netconf_profile_PCc", LogType::Placeholder);
		cafeExportRegisterFunc(SetPrimaryDnsServer, "nn_ac", "SetPrimaryDnsServer__Q2_2nn2acFP16netconf_profile_PCc", LogType::Placeholder);
		cafeExportRegisterFunc(SetAlternativeDnsServer, "nn_ac", "SetAlternativeDnsServer__Q2_2nn2acFP16netconf_profile_PCc", LogType::Placeholder);

		// C-style wrappers
		cafeExportRegister("nn_ac", ACInitialize, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACFinalize, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACIsSuccess, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACIsFailure, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACGetConnectStatus, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACGetStatus, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACConnect, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACConnectAsync, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACConnectWithConfigId, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACConnectWithConfigIdAsync, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACConnectWithConfig, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACConnectWithConfigAsync, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACClose, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACCloseAll, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACGetConnectResult, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACGetLastErrorCode, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACGetLastDetailedErrorCode, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACIsApplicationConnected, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACIsConfigExisting, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACReadConfig, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACWriteConfig, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACDeleteConfig, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACStoreConfig, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACGetStartupId, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACSetStartupId, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACGetRunningConfig, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACGetAssignedAddress, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACGetAssignedSubnet, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACGetAssignedGateway, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACGetAssignedPreferedDns, LogType::Placeholder);
		cafeExportRegister("nn_ac", ACGetAssignedAlternativeDns, LogType::Placeholder);
	}
}

// used by other HLE modules (nn_fp NAT detection, nsysnet WD): emulated connection on and the host has a network
bool nn_ac_IsEmulatedConnectionAvailable()
{
	return nn_ac::IsConnectedNow();
}

void nnAc_load()
{
}

namespace nn::ac
{
	class : public COSModule
	{
		public:
		std::string_view GetName() override
		{
			return "nn_ac";
		}

		void RPLMapped() override
		{
			nn_ac::load();
		};
	}s_COSnnAcModule;

	COSModule* GetModule()
	{
		return &s_COSnnAcModule;
	}
}
