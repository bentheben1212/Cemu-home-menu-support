#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/OS/libs/coreinit/coreinit_IOS.h"
#include "Cafe/IOSU/legacy/iosu_act.h"
#include "Cafe/IOSU/legacy/iosu_ioctl.h"
#include "nn_act.h"
#include "Cafe/OS/libs/nn_common.h"
#include "Cafe/CafeSystem.h"
#include "Common/CafeString.h"

sint32 numAccounts = 1;

#define actPrepareRequest() \
StackAllocator<iosuActCemuRequest_t> _buf_actRequest; \
StackAllocator<ioBufferVector_t> _buf_bufferVector; \
iosuActCemuRequest_t* actRequest = _buf_actRequest.GetPointer(); \
ioBufferVector_t* actBufferVector = _buf_bufferVector.GetPointer(); \
memset(actRequest, 0, sizeof(iosuActCemuRequest_t)); \
memset(actBufferVector, 0, sizeof(ioBufferVector_t)); \
actBufferVector->buffer = (uint8*)actRequest;

#define actPrepareRequest2() \
StackAllocator<iosuActCemuRequest_t> _buf_actRequest; \
iosuActCemuRequest_t* actRequest = _buf_actRequest.GetPointer(); \
memset(actRequest, 0, sizeof(iosuActCemuRequest_t));

uint32 getNNReturnCode(uint32 iosError, iosuActCemuRequest_t* actRequest)
{
	if ((iosError & 0x80000000) != 0)
		return iosError;
	return actRequest->returnCode;
}

uint32 _doCemuActRequest(iosuActCemuRequest_t* actRequest)
{
	StackAllocator<ioBufferVector_t> _buf_bufferVector;
	ioBufferVector_t* actBufferVector = _buf_bufferVector.GetPointer();
	memset(actBufferVector, 0, sizeof(ioBufferVector_t));
	actBufferVector->buffer = (uint8*)actRequest;

	uint32 ioctlResult = __depr__IOS_Ioctlv(IOS_DEVICE_ACT, IOSU_ACT_REQUEST_CEMU, 1, 1, actBufferVector);
	return getNNReturnCode(ioctlResult, actRequest);
}

namespace nn
{
namespace act
{
		
		uint32 GetPersistentIdEx(uint8 slot)
		{
			actPrepareRequest();
			actRequest->requestCode = IOSU_ARC_PERSISTENTID;
			actRequest->accountSlot = slot;

			__depr__IOS_Ioctlv(IOS_DEVICE_ACT, IOSU_ACT_REQUEST_CEMU, 1, 1, actBufferVector);

			return actRequest->resultU32.u32;
		}

		uint32 GetMiiEx(void* miiData, uint8 slot)
		{
			actPrepareRequest2();
			actRequest->requestCode = IOSU_ARC_MIIDATA;
			actRequest->accountSlot = slot;

			uint32 result = _doCemuActRequest(actRequest);
			memcpy(miiData, actRequest->resultBinary.binBuffer, MII_FFL_STORAGE_SIZE);

			return result;
		}

		uint32 GetUuidEx(uint8* uuid, uint8 slot, sint32 name)
		{
			actPrepareRequest2();
			actRequest->requestCode = IOSU_ARC_UUID;
			actRequest->accountSlot = slot;
			actRequest->uuidName = name;

			uint32 result = _doCemuActRequest(actRequest);

			memcpy(uuid, actRequest->resultBinary.binBuffer, 16);

			return result;
		}

		uint32 GetSimpleAddressIdEx(uint32be* simpleAddressId, uint8 slot)
		{
			actPrepareRequest2();
			actRequest->requestCode = IOSU_ARC_SIMPLEADDRESS;
			actRequest->accountSlot = slot;

			uint32 result = _doCemuActRequest(actRequest);

			*simpleAddressId = actRequest->resultU32.u32;

			return result;
		}

		uint32 GetTransferableIdEx(uint64* transferableId, uint32 unique, uint8 slot)
		{
			actPrepareRequest2();
			actRequest->requestCode = IOSU_ARC_TRANSFERABLEID;
			actRequest->accountSlot = slot;
			actRequest->unique = unique;

			uint32 result = _doCemuActRequest(actRequest);

			*transferableId = _swapEndianU64(actRequest->resultU64.u64);

			return result;
		}

		uint32 AcquireIndependentServiceToken(independentServiceToken_t* token, const char* clientId, uint32 cacheDurationInSeconds)
		{
			memset(token, 0, sizeof(independentServiceToken_t));
			actPrepareRequest();
			actRequest->accountSlot = iosu::act::ACT_SLOT_CURRENT;
			actRequest->requestCode = IOSU_ARC_ACQUIREINDEPENDENTTOKEN;
			actRequest->titleId = CafeSystem::GetForegroundTitleId();
			actRequest->titleVersion = CafeSystem::GetForegroundTitleVersion();
			actRequest->expiresIn = cacheDurationInSeconds;
			strcpy(actRequest->clientId, clientId);

			uint32 resultCode = __depr__IOS_Ioctlv(IOS_DEVICE_ACT, IOSU_ACT_REQUEST_CEMU, 1, 1, actBufferVector);

			memcpy(token, actRequest->resultBinary.binBuffer, sizeof(independentServiceToken_t));
			return getNNReturnCode(resultCode, actRequest);
		}

		sint64 GetUtcOffset()
		{
			return ((ppcCyclesSince2000 / ESPRESSO_CORE_CLOCK) - (ppcCyclesSince2000_UTC / ESPRESSO_CORE_CLOCK)) * 1'000'000;
		}

		sint32 GetUtcOffsetEx(sint64be* pOutOffset, uint8 slotNo)
		{

			if (!pOutOffset)
				return 0xc0712c80;

			*pOutOffset = GetUtcOffset();
			return 0;
		}

		nnResult GetTimeZoneId(CafeString<65>* outTimezoneId)
		{
			// return a placeholder timezone id for now
			// in the future we should emulated this correctly and read the timezone from the account via IOSU
			outTimezoneId->assign("Europe/London");
			return 0;
		}

		sint32 g_initializeCount = 0; // inc in Initialize and dec in Finalize
		uint32 Initialize()
		{
			// usually uses a mutex which is initialized in -> global constructor keyed to'_17_act_shim_util_cpp
			if (g_initializeCount == 0)
			{
				actPrepareRequest();
				actRequest->requestCode = IOSU_ARC_INIT;

				__depr__IOS_Ioctlv(IOS_DEVICE_ACT, IOSU_ACT_REQUEST_CEMU, 1, 1, actBufferVector);
			}

			g_initializeCount++;

			return 0;
		}

		NN_ERROR_CODE GetErrorCode(betype<nnResult>* nnResult)
		{
			NN_ERROR_CODE errCode = NNResultToErrorCode(*nnResult, NN_RESULT_MODULE_NN_ACT);
			return errCode;
		}
	}
}


// adds an empty, unsaved account in the next free slot (the Wii U Menu's "add a user"). The menu then loads the
// last slot (GetNumOfAccounts) and has its Mii made before CommitConsoleAccount saves it
void nnActExport_CreateConsoleAccount(PPCInterpreter_t* hCPU)
{
	uint8 slot = 0;
	uint32 r = iosu::act::CreateConsoleAccount(slot);
	cemuLog_log(LogType::Force, "nn_act.CreateConsoleAccount() -> 0x{:08x} (slot {})", r, slot);
	osLib_returnFromFunction(hCPU, r);
}

void nnActExport_GetNumOfAccounts(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "nn_act.GetNumOfAccounts()");
	uint8 count = iosu::act::GetNumOfAccounts();
	osLib_returnFromFunction(hCPU, count != 0 ? count : numAccounts); // account count
}

void nnActExport_IsSlotOccupied(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "nn_act.IsSlotOccupied({})", hCPU->gpr[3]);
	ppcDefineParamU8(slot, 0);
	
	osLib_returnFromFunction(hCPU, nn::act::GetPersistentIdEx(slot) != 0 ? 1 : 0);
}

uint32 GetAccountIdEx(char* accountId, uint8 slot)
{
	// returns zero for non-network accounts?
	actPrepareRequest2();
	actRequest->requestCode = IOSU_ARC_ACCOUNT_ID;
	actRequest->accountSlot = slot;

	uint32 result = _doCemuActRequest(actRequest);

	strcpy(accountId, actRequest->resultString.strBuffer);

	return result;
}

uint32 GetPrincipalIdEx(uint32be* principalId, uint8 slot)
{
	actPrepareRequest2();
	actRequest->requestCode = IOSU_ARC_PRINCIPALID;
	actRequest->accountSlot = slot;

	uint32 result = _doCemuActRequest(actRequest);

	*principalId = actRequest->resultU32.u32;

	return result;
}

uint32 GetCountryEx(char* country, uint8 slot)
{
	actPrepareRequest2();
	actRequest->requestCode = IOSU_ARC_COUNTRY;
	actRequest->accountSlot = slot;

	uint32 result = _doCemuActRequest(actRequest);

	strcpy(country, actRequest->resultString.strBuffer);

	return result;
}

uint32 IsNetworkAccount(uint8* isNetworkAccount, uint8 slot)
{
	actPrepareRequest2();
	actRequest->requestCode = IOSU_ARC_ISNETWORKACCOUNT;
	actRequest->accountSlot = slot;

	uint32 result = _doCemuActRequest(actRequest);

	*isNetworkAccount = (actRequest->resultU32.u32 != 0) ? 1 : 0;

	return result;
}

void nnActExport_IsNetworkAccount(PPCInterpreter_t* hCPU)
{
	//cemuLog_logDebug(LogType::Force, "nn_act.IsNetworkAccount()");
	uint8 isNetAcc = 0;
	IsNetworkAccount(&isNetAcc, 0xFE);
	osLib_returnFromFunction(hCPU, isNetAcc);
}

void nnActExport_IsNetworkAccountEx(PPCInterpreter_t* hCPU)
{
	ppcDefineParamU8(slot, 0);
	cemuLog_logDebug(LogType::Force, "nn_act.IsNetworkAccountEx({})", slot);
	uint8 isNetAcc = 0;
	IsNetworkAccount(&isNetAcc, slot);
	osLib_returnFromFunction(hCPU, isNetAcc);
}

void nnActExport_GetSimpleAddressId(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "nn_act.GetSimpleAddressId()");

	uint32be simpleAddressId;
	nn::act::GetSimpleAddressIdEx(&simpleAddressId, iosu::act::ACT_SLOT_CURRENT);

	osLib_returnFromFunction(hCPU, (uint32)simpleAddressId);
}

void nnActExport_GetSimpleAddressIdEx(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "nn_act.GetSimpleAddressIdEx(0x{:08x}, {})", hCPU->gpr[3], hCPU->gpr[4] & 0xFF);

	ppcDefineParamU32BEPtr(simpleAddressId, 0);
	ppcDefineParamU8(slot, 1);

	nn::act::GetSimpleAddressIdEx(simpleAddressId, slot);

	osLib_returnFromFunction(hCPU, 0); // ResultSuccess
}

void nnActExport_GetPrincipalId(PPCInterpreter_t* hCPU)
{
	// return error for non-nnid accounts?
	uint32be principalId;
	GetPrincipalIdEx(&principalId, iosu::act::ACT_SLOT_CURRENT);
	osLib_returnFromFunction(hCPU, (uint32)principalId);
}

void nnActExport_GetPrincipalIdEx(PPCInterpreter_t* hCPU)
{
	// return error for non-nnid accounts?
	cemuLog_logDebug(LogType::Force, "nn_act.GetPrincipalIdEx(0x{:08x}, {})", hCPU->gpr[3], hCPU->gpr[4]&0xFF);
	ppcDefineParamU32BEPtr(principalId, 0);
	ppcDefineParamU8(slot, 1);
	GetPrincipalIdEx(principalId, slot);
	
	osLib_returnFromFunction(hCPU, 0); // ResultSuccess
}

void nnActExport_GetTransferableId(PPCInterpreter_t* hCPU)
{
	ppcDefineParamU32(unique, 0);

	cemuLog_logDebug(LogType::Force, "nn_act.GetTransferableId(0x{:08x})", hCPU->gpr[3]);

	uint64 transferableId;
	uint32 r = nn::act::GetTransferableIdEx(&transferableId, unique, iosu::act::ACT_SLOT_CURRENT);
	if (NN_RESULT_IS_FAILURE(r))
	{
		transferableId = 0;
	}

	osLib_returnFromFunction64(hCPU, _swapEndianU64(transferableId));
}

void nnActExport_GetTransferableIdEx(PPCInterpreter_t* hCPU)
{
	ppcDefineParamStructPtr(transferableId, uint64, 0);
	ppcDefineParamU32(unique, 1);
	ppcDefineParamU8(slot, 2);

	cemuLog_logDebug(LogType::Force, "nn_act.GetTransferableIdEx(0x{:08x}, 0x{:08x}, {})", hCPU->gpr[3], hCPU->gpr[4], hCPU->gpr[5] & 0xFF);
	
	uint32 r = nn::act::GetTransferableIdEx(transferableId, unique, slot);

	osLib_returnFromFunction(hCPU, 0); // ResultSuccess
}

void nnActExport_GetPersistentId(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "nn_act.GetPersistentId()");
	uint32 persistentId = nn::act::GetPersistentIdEx(iosu::act::ACT_SLOT_CURRENT);
	osLib_returnFromFunction(hCPU, persistentId);
}

void nnActExport_GetPersistentIdEx(PPCInterpreter_t* hCPU)
{
	ppcDefineParamU8(slot, 0);
	cemuLog_logDebug(LogType::Force, "nn_act.GetPersistentIdEx({})", slot);

	uint32 persistentId = nn::act::GetPersistentIdEx(slot);

	osLib_returnFromFunction(hCPU, persistentId);
}

void nnActExport_GetCountry(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "nn_act.GetCountry(0x{:08x})", hCPU->gpr[3]);
	ppcDefineParamStr(country, 0);
	uint32 r = GetCountryEx(country, iosu::act::ACT_SLOT_CURRENT);
	osLib_returnFromFunction(hCPU, r);
}

bool g_isParentalControlCheckEnabled = false;
void nnActExport_EnableParentalControlCheck(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "nn_act.EnableParentalControlCheck({})", hCPU->gpr[3]);
	ppcDefineParamU8(isEnabled, 0);
	g_isParentalControlCheckEnabled = isEnabled != 0;
	osLib_returnFromFunction(hCPU, 0);
}

void nnActExport_IsParentalControlCheckEnabled(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "nn_act.IsParentalControlCheckEnabled() -> {}", g_isParentalControlCheckEnabled);
	osLib_returnFromFunction(hCPU, g_isParentalControlCheckEnabled);
}

void nnActExport_GetHostServerSettings(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "GetHostServerSettings() - stub");
	ppcDefineParamStr(ukn, 1);
	strcpy(ukn, "");
	osLib_returnFromFunction(hCPU, 0x00000000);
}

void nnActExport_GetMii(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "nn_act.GetMii(...)");
	ppcDefineParamUStr(miiData, 0);
	uint32 r = nn::act::GetMiiEx(miiData, iosu::act::ACT_SLOT_CURRENT);
	osLib_returnFromFunction(hCPU, r);
}

void nnActExport_GetMiiEx(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "nn_act.GetMiiEx(...)");
	ppcDefineParamUStr(miiData, 0);
	ppcDefineParamU8(slot, 1);
	uint32 r = nn::act::GetMiiEx(miiData, slot);
	osLib_returnFromFunction(hCPU, r);
}

// GetMiiImageEx(uint32* imageSizeOut, void* buffer, uint32 bufferSize, ACTMiiImageType type, uint8 slot)
void nnActExport_GetMiiImageEx(PPCInterpreter_t* hCPU)
{
	ppcDefineParamMEMPTR(imageSizeOut, uint32be, 0);
	ppcDefineParamMEMPTR(buffer, uint8, 1);
	ppcDefineParamU32(bufferSize, 2);
	ppcDefineParamU32(imageType, 3);
	ppcDefineParamU8(slot, 4);
	uint32 imageSize = 0;
	uint32 r = iosu::act::GetMiiImage(slot, imageType, buffer.GetPtr(), bufferSize, imageSize);
	if (imageSizeOut)
		*imageSizeOut = imageSize;
	static uint32 s_logCount = 0;
	if (s_logCount < 8)
	{
		s_logCount++;
		if (r == 0)
			cemuLog_log(LogType::Force, "nn_act.GetMiiImageEx(type {}, slot {}, buffer size 0x{:x}) -> 0x{:x} bytes (LR 0x{:08x})", imageType, slot, bufferSize, imageSize, hCPU->spr.LR);
		else
			cemuLog_log(LogType::Force, "nn_act.GetMiiImageEx(type {}, slot {}, buffer size 0x{:x}) -> 0x{:08x}: no Mii image stored (LR 0x{:08x})", imageType, slot, bufferSize, r, hCPU->spr.LR);
	}
	osLib_returnFromFunction(hCPU, r);
}

void nnActExport_GetMiiName(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "GetMiiName(0x{:08x})", hCPU->gpr[3]);
	ppcDefineParamWStrBE(miiName, 0);

	StackAllocator<FFLData_t> miiData;

	uint32 r = nn::act::GetMiiEx(&miiData, iosu::act::ACT_SLOT_CURRENT);
	// extract name
	sint32 miiNameLength = 0;
	for (sint32 i = 0; i < MII_FFL_NAME_LENGTH; i++)
	{
		miiName[i] = miiData->miiName[i];
		if (miiData->miiName[i] == (const uint16be)'\0')
			break;
		miiNameLength = i+1;
	}
	miiName[miiNameLength] = '\0';

	osLib_returnFromFunction(hCPU, 0);
}

void nnActExport_GetMiiNameEx(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "GetMiiNameEx(0x{:08x}, {})", hCPU->gpr[3], hCPU->gpr[4] & 0xFF);
	ppcDefineParamWStrBE(miiName, 0);
	ppcDefineParamU8(slot, 1);

	StackAllocator<FFLData_t> miiData;

	uint32 r = nn::act::GetMiiEx(&miiData, slot);
	// extract name
	sint32 miiNameLength = 0;
	for (sint32 i = 0; i < MII_FFL_NAME_LENGTH; i++)
	{
		miiName[i] = miiData->miiName[i];
		if (miiData->miiName[i] == (const uint16be)'\0')
			break;
		miiNameLength = i + 1;
	}
	miiName[miiNameLength] = '\0';

	osLib_returnFromFunction(hCPU, 0);
}

typedef struct  
{
	uint32be ukn00;
	uint32be ukn04; // transferable id high?
	uint32be accountTransferableIdLow; //
	uint32be ukn0C;
	uint32be ukn10;
	uint32be ukn14;
	uint32be ukn18;
	uint32be ukn1C;
	uint32be ukn20;
	uint32be ukn24;
	uint32be ukn28;
	uint32be ukn2C;
	uint32be ukn30;
	uint32be ukn34;
	uint32be ukn38;
	uint32be ukn3C;
	uint32be ukn40;
	uint32be ukn44;
	uint32be ukn48;
	uint32be ukn4C;
	uint32be ukn50;
	uint32be ukn54;
	uint32be tlsModuleIndex;
	uint32be ukn5C;
}FFLStoreDataDepr_t;

static_assert(sizeof(FFLStoreDataDepr_t) == 96);

void nnActExport_UpdateMii(PPCInterpreter_t* hCPU)
{
	if (sizeof(FFLStoreDataDepr_t) != MII_FFL_STORAGE_SIZE)
		assert_dbg();

	// UpdateMii(uint8 slot, const FFLStoreData& data, const wchar_t* name, then 8x (const void* image, uint32 size))
	ppcDefineParamU8(slot, 0);
	ppcDefineParamStructPtr(fflStoreData, uint8, 1);
	ppcDefineParamStructPtr(nameBE, uint16be, 2);
	if (!fflStoreData)
	{
		osLib_returnFromFunction(hCPU, BUILD_NN_RESULT(NN_RESULT_LEVEL_LVL6, NN_RESULT_MODULE_NN_ACT, 0x12F00)); // invalid value
		return;
	}
	uint16 name[MII_FFL_NAME_LENGTH + 1]{};
	if (nameBE)
	{
		for (sint32 i = 0; i < MII_FFL_NAME_LENGTH && nameBE[i] != 0; i++)
			name[i] = nameBE[i];
	}
	std::array<std::vector<uint8>, 8> images;
	std::string imageInfo;
	for (uint32 i = 0; i < 8; i++)
	{
		uint32 imageAddr = PPCInterpreter_getCallParamU32(hCPU, 3 + i * 2);
		uint32 imageSize = PPCInterpreter_getCallParamU32(hCPU, 4 + i * 2);
		if (imageAddr == MPTR_NULL || imageSize == 0 || imageSize > 0x100000)
		{
			imageInfo += fmt::format(" [{}: none]", i);
			continue;
		}
		const uint8* p = memory_getPointerFromVirtualOffset(imageAddr);
		images[i].assign(p, p + imageSize);
		imageInfo += fmt::format(" [{}: 0x{:x} bytes, {:02x}{:02x}{:02x}{:02x}{:02x}{:02x}{:02x}{:02x}]", i, imageSize,
			p[0], imageSize > 1 ? p[1] : 0, imageSize > 2 ? p[2] : 0, imageSize > 3 ? p[3] : 0, imageSize > 4 ? p[4] : 0, imageSize > 5 ? p[5] : 0, imageSize > 6 ? p[6] : 0, imageSize > 7 ? p[7] : 0);
	}
	cemuLog_log(LogType::Force, "nn_act.UpdateMii(slot {}) images:{} (LR 0x{:08x})", slot, imageInfo, hCPU->spr.LR);
	uint32 r = iosu::act::UpdateMii(slot, fflStoreData, nameBE ? name : nullptr, std::move(images));
	osLib_returnFromFunction(hCPU, r);
}

void nnActExport_GetUuid(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "nn_act.GetUuid(0x{:08x})", hCPU->gpr[3]);
	ppcDefineParamUStr(uuid, 0);
	nn::act::GetUuidEx(uuid, iosu::act::ACT_SLOT_CURRENT);
	osLib_returnFromFunction(hCPU, 0); // 0 -> result ok
}

void nnActExport_GetUuidEx(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "nn_act.GetUuidEx(0x{:08x},0x{:02x})", hCPU->gpr[3], hCPU->gpr[3]&0xFF);
	ppcDefineParamUStr(uuid, 0);
	ppcDefineParamU8(slot, 1);
	nn::act::GetUuidEx(uuid, slot);
	osLib_returnFromFunction(hCPU, 0); // 0 -> result ok
}

void nnActExport_GetUuidEx2(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "nn_act.GetUuidEx(0x{:08x},0x{:02x},0x{:08x})", hCPU->gpr[3], hCPU->gpr[4], hCPU->gpr[5]);
	ppcDefineParamUStr(uuid, 0);
	ppcDefineParamU8(slot, 1);
	ppcDefineParamS32(name, 2);
	nn::act::GetUuidEx(uuid, iosu::act::ACT_SLOT_CURRENT, name);
	osLib_returnFromFunction(hCPU, 0); // 0 -> result ok
}

void nnActExport_GetAccountId(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "nn_act.GetAccountId(0x{:08x})", hCPU->gpr[3]);
	ppcDefineParamUStr(accId, 0);
	GetAccountIdEx((char*)accId, iosu::act::ACT_SLOT_CURRENT);
	osLib_returnFromFunction(hCPU, 0);
}

void nnActExport_GetAccountIdEx(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "nn_act.GetAccountIdEx(0x{:08x}, 0x{:02x})", hCPU->gpr[3], hCPU->gpr[3] & 0xFF);
	ppcDefineParamUStr(accId, 0);
	ppcDefineParamU8(slot, 1);
	GetAccountIdEx((char*)accId, slot);
	osLib_returnFromFunction(hCPU, 0);
}

void nnActExport_GetParentalControlSlotNoEx(PPCInterpreter_t* hCPU)
{
	// GetParentalControlSlotNoEx(uint8* output, uint8 slot)
	cemuLog_logDebug(LogType::Force, "nn_act.GetParentalControlSlotNoEx(0x{:08x}, 0x{:02x})", hCPU->gpr[3], hCPU->gpr[4]);
	//memory_writeU8(hCPU->gpr[3], 0x01); // returned slot no (slot indices start at 1)
	memory_writeU8(hCPU->gpr[3], 1); // 0 -> No parental control for slot?
	//memory_writeU8(hCPU->gpr[3], 0); // 0 -> No parental control for slot?
	osLib_returnFromFunction(hCPU, 0);
}

void nnActExport_GetDefaultAccount(PPCInterpreter_t* hCPU)
{
	osLib_returnFromFunction(hCPU, iosu::act::GetDefaultAccountSlot());
}

void nnActExport_GetSlotNo(PPCInterpreter_t* hCPU)
{
	// slot of the current (loaded) account, 1 is the first slot (0 is invalid: no account loaded)
	// only the Wii U Menu unloads accounts (user switch, adding a user). Other titles opened meanwhile, such as the HOME
	// Menu, still see the last account: they stop themselves on slot 0
	const uint64 titleId = CafeSystem::GetForegroundTitleId();
	const bool isWiiUMenu = (titleId >> 32) == 0x00050010 && ((uint32)titleId & 0xFFFF00FF) == 0x10040000;
	if (iosu::act::IsAccountUnloaded() && isWiiUMenu)
	{
		cemuLog_log(LogType::Force, "nn_act.GetSlotNo() -> 0 (account unloaded)");
		osLib_returnFromFunction(hCPU, 0);
		return;
	}
	osLib_returnFromFunction(hCPU, iosu::act::getCurrentAccountSlot());
}

void nnActExport_GetSlotNoEx(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "nn_act.GetSlotNoEx(...)");
	// get slot no by uuid
	ppcDefineParamUStr(uuid, 0);

	// get slot no for a specific uuid
	for (uint8 i = 1; i < 12; i++)
	{
		uint8 accUuid[16]{};
		nn::act::GetUuidEx(accUuid, i);
		if (memcmp(uuid, accUuid, 16) == 0)
		{
			osLib_returnFromFunction(hCPU, i);
			return;
		}
	}

	cemu_assert_debug(false); // suspicious behavior?

	osLib_returnFromFunction(hCPU, 0); // account not found
}

void nnActExport_Initialize(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "nn_act.Initialize()");

	nn::act::Initialize();

	osLib_returnFromFunction(hCPU, 0);
}

void nnActExport_HasNfsAccount(PPCInterpreter_t* hCPU)
{
	cemuLog_logDebug(LogType::Force, "Called nn_act.HasNfsAccount");
	osLib_returnFromFunction(hCPU, 1); // Nfs = Nintendo Friend System? (Splatoon tries to call nn_fp.RegisterAccount if we set this to false)
}

typedef struct  
{
	/* +0x000 */ char token[0x201]; // /nex_token/token
	/* +0x201 */ uint8 padding201[3];
	/* +0x204 */ char nexPassword[0x41]; // /nex_token/nex_password
	/* +0x245 */ uint8 padding245[3];
	/* +0x248 */ char host[0x10]; // /nex_token/host
	/* +0x258 */ uint16be port; // /nex_token/port
	/* +0x25A */ uint16be padding25A;
}nexServiceToken_t;

static_assert(sizeof(nexServiceToken_t) == 0x25C, "nexServiceToken_t has invalid size");

void nnActExport_AcquireNexServiceToken(PPCInterpreter_t* hCPU)
{
	ppcDefineParamStructPtr(token, nexServiceToken_t, 0);
	ppcDefineParamU32(serverId, 1);
	memset(token, 0, sizeof(nexServiceToken_t));
	actPrepareRequest();
	actRequest->accountSlot = iosu::act::ACT_SLOT_CURRENT;
	actRequest->requestCode = IOSU_ARC_ACQUIRENEXTOKEN;
	actRequest->titleId = CafeSystem::GetForegroundTitleId();
	actRequest->titleVersion = CafeSystem::GetForegroundTitleVersion();
	actRequest->serverId = serverId;

	uint32 resultCode = __depr__IOS_Ioctlv(IOS_DEVICE_ACT, IOSU_ACT_REQUEST_CEMU, 1, 1, actBufferVector);

	memcpy(token, actRequest->resultBinary.binBuffer, sizeof(nexServiceToken_t));

	cemuLog_logDebug(LogType::Force, "Called nn_act.AcquireNexServiceToken");
	osLib_returnFromFunction(hCPU, getNNReturnCode(resultCode, actRequest));
}

void nnActExport_AcquireIndependentServiceToken(PPCInterpreter_t* hCPU)
{
	ppcDefineParamMEMPTR(token, independentServiceToken_t, 0);
	ppcDefineParamMEMPTR(clientId, const char, 1);
	uint32 result = nn::act::AcquireIndependentServiceToken(token.GetPtr(), clientId.GetPtr(), 0);
	osLib_returnFromFunction(hCPU, result);
}

void nnActExport_AcquireIndependentServiceToken2(PPCInterpreter_t* hCPU)
{
	ppcDefineParamStructPtr(token, independentServiceToken_t, 0);
	ppcDefineParamMEMPTR(clientId, const char, 1);
	ppcDefineParamU32(cacheDurationInSeconds, 2); 
	uint32 result = nn::act::AcquireIndependentServiceToken(token, clientId.GetPtr(), cacheDurationInSeconds);
	osLib_returnFromFunction(hCPU, result);
}

void nnActExport_AcquireEcServiceToken(PPCInterpreter_t* hCPU)
{
	ppcDefineParamMEMPTR(pEcServiceToken, independentServiceToken_t, 0);
	uint32 result = nn::act::AcquireIndependentServiceToken(pEcServiceToken.GetPtr(), "71a6f5d6430ea0183e3917787d717c46", 0);
	osLib_returnFromFunction(hCPU, result);
}

void nnActExport_AcquirePrincipalIdByAccountId(PPCInterpreter_t* hCPU)
{
	ppcDefineParamMEMPTR(principalId, uint32be, 0);
	ppcDefineParamMEMPTR(nnid, char, 1);
	ppcDefineParamU32(ukn, 2); // some option, can be 0 or 1 ?
	cemuLog_logDebug(LogType::Force, "nn_act.AcquirePrincipalIdByAccountId(0x{:08x},\"{}\", {}) - last param unknown", principalId.GetMPTR(), nnid.GetPtr(), ukn);
	actPrepareRequest2();
	actRequest->requestCode = IOSU_ARC_ACQUIREPIDBYNNID;
	strcpy(actRequest->clientId, nnid.GetPtr());

	uint32 result = _doCemuActRequest(actRequest);

	*principalId.GetPtr() = actRequest->resultU32.u32;

	osLib_returnFromFunction(hCPU, result);
}

namespace nn::act
{
	/* account management, used by the Wii U Menu */

	static void _LogAccountCall(std::string_view msg)
	{
		// first calls only, these are polled every frame by some titles
		static uint32 s_count = 0;
		if (s_count < 48)
		{
			s_count++;
			cemuLog_log(LogType::Force, "nn_act.{}", msg);
		}
	}

	uint32 LoadConsoleAccount(uint8 slot, uint32 loadOption, const char* password, bool isTimeoutRequired)
	{
		return iosu::act::LoadConsoleAccount(slot, loadOption, password && *password, isTimeoutRequired);
	}

	uint32 UnloadConsoleAccount()
	{
		return iosu::act::UnloadConsoleAccount();
	}

	bool IsPasswordCacheEnabledEx(uint8 slot)
	{
		return iosu::act::IsPasswordCacheEnabled(slot);
	}

	bool IsServerAccountActiveEx(uint8 slot)
	{
		return iosu::act::IsServerAccountActive(slot);
	}

	bool IsServerAccountDeletedEx(uint8 slot)
	{
		return iosu::act::IsServerAccountDeleted(slot);
	}

	// accounts loaded from disk are committed, a new one from CreateConsoleAccount only after CommitConsoleAccount
	bool IsCommittedEx(uint8 slot)
	{
		bool committed = iosu::act::IsCommitted(slot);
		_LogAccountCall(fmt::format("IsCommittedEx({}) -> {}", slot, committed));
		return committed;
	}

	// a per-console value derived from the device id. Cemu has no device id, so a fixed value is used
	uint32 GetDeviceHash(uint64be* hashOut)
	{
		if (!hashOut)
			return 0xC0712F00; // invalid value
		*hashOut = 0x00C3A4D5E6F70819ULL;
		return 0;
	}

	uint32 CommitConsoleAccount(uint8 slot)
	{
		uint32 r = iosu::act::CommitConsoleAccount(slot);
		cemuLog_log(LogType::Force, "nn_act.CommitConsoleAccount({}) -> 0x{:08x}", slot, r);
		return r;
	}

	// User Settings' "Delete User". The name is the one 3DS ACT uses; if the Wii U's differs, log.txt shows it as unsupported
	uint32 DeleteConsoleAccount(uint8 slot)
	{
		uint32 r = iosu::act::DeleteConsoleAccount(slot);
		cemuLog_log(LogType::Force, "nn_act.DeleteConsoleAccount({}) -> 0x{:08x}", slot, r);
		return r;
	}

	uint32 SetDefaultAccount(uint8 slot)
	{
		uint32 r = iosu::act::SetDefaultAccountSlot(slot);
		_LogAccountCall(fmt::format("SetDefaultAccount({}) -> 0x{:08x}", slot, r));
		return r;
	}

	uint32 GetBirthdayEx(uint16be* year, uint8* month, uint8* day, uint8 slot)
	{
		uint16 y = 0;
		uint8 m = 0, d = 0;
		uint32 r = iosu::act::GetBirthday(slot, y, m, d);
		if (year)
			*year = y;
		if (month)
			*month = m;
		if (day)
			*day = d;
		return r;
	}

	uint32 GetLastAuthenticationResultEx(uint8 slot)
	{
		return iosu::act::GetLastAuthenticationResult(slot);
	}

	uint32 GetHostServerSettingsEx(uint32be* nnasType, uint32be* nfsType, uint8* nfsNo, uint8 slot)
	{
		uint32 nnas = 0, nfs = 0;
		uint8 no = 0;
		uint32 r = iosu::act::GetHostServerSettings(slot, nnas, nfs, no);
		if (nnasType)
			*nnasType = nnas;
		if (nfsType)
			*nfsType = nfs;
		if (nfsNo)
			*nfsNo = no;
		return r;
	}

	uint32 AcquireAccountToken()
	{
		uint32 r = iosu::act::AcquireAccountToken();
		_LogAccountCall(fmt::format("AcquireAccountToken() -> 0x{:08x}{}", r, r != 0 ? " (offline account or online play off)" : ""));
		return r;
	}

	uint32 Cancel()
	{
		return 0;
	}

	uint32 Finalize()
	{
		if (g_initializeCount > 0)
			g_initializeCount--;
		return 0;
	}

	class : public COSModule
	{
		public:
		std::string_view GetName() override
		{
			return "nn_act";
		}

		void RPLMapped() override
		{
			g_initializeCount = 0;
			g_isParentalControlCheckEnabled = false;
			osLib_addFunction("nn_act", "Initialize__Q2_2nn3actFv", nnActExport_Initialize);

			osLib_addFunction("nn_act", "CreateConsoleAccount__Q2_2nn3actFv", nnActExport_CreateConsoleAccount);

			osLib_addFunction("nn_act", "GetNumOfAccounts__Q2_2nn3actFv", nnActExport_GetNumOfAccounts);
			osLib_addFunction("nn_act", "IsSlotOccupied__Q2_2nn3actFUc", nnActExport_IsSlotOccupied);
			osLib_addFunction("nn_act", "GetSlotNo__Q2_2nn3actFv", nnActExport_GetSlotNo);
			osLib_addFunction("nn_act", "GetSlotNoEx__Q2_2nn3actFRC7ACTUuid", nnActExport_GetSlotNoEx);
			osLib_addFunction("nn_act", "IsNetworkAccount__Q2_2nn3actFv", nnActExport_IsNetworkAccount);
			osLib_addFunction("nn_act", "IsNetworkAccountEx__Q2_2nn3actFUc", nnActExport_IsNetworkAccountEx);
			// account id
			osLib_addFunction("nn_act", "GetAccountId__Q2_2nn3actFPc", nnActExport_GetAccountId);
			osLib_addFunction("nn_act", "GetAccountIdEx__Q2_2nn3actFPcUc", nnActExport_GetAccountIdEx);
			// simple address
			osLib_addFunction("nn_act", "GetSimpleAddressId__Q2_2nn3actFv", nnActExport_GetSimpleAddressId);
			osLib_addFunction("nn_act", "GetSimpleAddressIdEx__Q2_2nn3actFPUiUc", nnActExport_GetSimpleAddressIdEx);
			// principal id
			osLib_addFunction("nn_act", "GetPrincipalId__Q2_2nn3actFv", nnActExport_GetPrincipalId);
			osLib_addFunction("nn_act", "GetPrincipalIdEx__Q2_2nn3actFPUiUc", nnActExport_GetPrincipalIdEx);
			// transferable id
			osLib_addFunction("nn_act", "GetTransferableId__Q2_2nn3actFUi", nnActExport_GetTransferableId);
			osLib_addFunction("nn_act", "GetTransferableIdEx__Q2_2nn3actFPULUiUc", nnActExport_GetTransferableIdEx);
			// persistent id
			osLib_addFunction("nn_act", "GetPersistentId__Q2_2nn3actFv", nnActExport_GetPersistentId);
			osLib_addFunction("nn_act", "GetPersistentIdEx__Q2_2nn3actFUc", nnActExport_GetPersistentIdEx);
			// country
			osLib_addFunction("nn_act", "GetCountry__Q2_2nn3actFPc", nnActExport_GetCountry);
			// timezone
			cafeExportRegisterFunc(nn::act::GetTimeZoneId, "nn_act", "GetTimeZoneId__Q2_2nn3actFPc", LogType::Placeholder);

			// parental
			osLib_addFunction("nn_act", "EnableParentalControlCheck__Q2_2nn3actFb", nnActExport_EnableParentalControlCheck);
			osLib_addFunction("nn_act", "IsParentalControlCheckEnabled__Q2_2nn3actFv", nnActExport_IsParentalControlCheckEnabled);

			osLib_addFunction("nn_act", "GetMii__Q2_2nn3actFP12FFLStoreData", nnActExport_GetMii);
			osLib_addFunction("nn_act", "GetMiiEx__Q2_2nn3actFP12FFLStoreDataUc", nnActExport_GetMiiEx);
			osLib_addFunction("nn_act", "GetMiiImageEx__Q2_2nn3actFPUiPvUi15ACTMiiImageTypeUc", nnActExport_GetMiiImageEx);
			osLib_addFunction("nn_act", "GetMiiName__Q2_2nn3actFPw", nnActExport_GetMiiName);
			osLib_addFunction("nn_act", "GetMiiNameEx__Q2_2nn3actFPwUc", nnActExport_GetMiiNameEx);

			osLib_addFunction("nn_act", "UpdateMii__Q2_2nn3actFUcRC12FFLStoreDataPCwPCvUiT4T5T4T5T4T5T4T5T4T5T4T5T4T5T4T5", nnActExport_UpdateMii);

			osLib_addFunction("nn_act", "GetUuid__Q2_2nn3actFP7ACTUuid", nnActExport_GetUuid);
			osLib_addFunction("nn_act", "GetUuidEx__Q2_2nn3actFP7ACTUuidUc", nnActExport_GetUuidEx);
			osLib_addFunction("nn_act", "GetUuidEx__Q2_2nn3actFP7ACTUuidUcUi", nnActExport_GetUuidEx2);

			osLib_addFunction("nn_act", "GetParentalControlSlotNoEx__Q2_2nn3actFPUcUc", nnActExport_GetParentalControlSlotNoEx);

			osLib_addFunction("nn_act", "GetDefaultAccount__Q2_2nn3actFv", nnActExport_GetDefaultAccount);
			cafeExportRegisterFunc(SetDefaultAccount, "nn_act", "SetDefaultAccount__Q2_2nn3actFUc", LogType::Placeholder);
			cafeExportRegisterFunc(CommitConsoleAccount, "nn_act", "CommitConsoleAccount__Q2_2nn3actFUc", LogType::Placeholder);
			cafeExportRegisterFunc(DeleteConsoleAccount, "nn_act", "DeleteConsoleAccount__Q2_2nn3actFUc", LogType::Placeholder);
			cafeExportRegisterFunc(LoadConsoleAccount, "nn_act", "LoadConsoleAccount__Q2_2nn3actFUc13ACTLoadOptionPCcb", LogType::Placeholder);
			cafeExportRegisterFunc(UnloadConsoleAccount, "nn_act", "UnloadConsoleAccount__Q2_2nn3actFv", LogType::Placeholder);
			cafeExportRegisterFunc(IsPasswordCacheEnabledEx, "nn_act", "IsPasswordCacheEnabledEx__Q2_2nn3actFUc", LogType::Placeholder);
			cafeExportRegisterFunc(IsServerAccountActiveEx, "nn_act", "IsServerAccountActiveEx__Q2_2nn3actFUc", LogType::Placeholder);
			cafeExportRegisterFunc(IsServerAccountDeletedEx, "nn_act", "IsServerAccountDeletedEx__Q2_2nn3actFUc", LogType::Placeholder);
			cafeExportRegisterFunc(IsCommittedEx, "nn_act", "IsCommittedEx__Q2_2nn3actFUc", LogType::Placeholder);
			cafeExportRegisterFunc(GetDeviceHash, "nn_act", "GetDeviceHash__Q2_2nn3actFPUL", LogType::Placeholder);
			cafeExportRegisterFunc(GetBirthdayEx, "nn_act", "GetBirthdayEx__Q2_2nn3actFPUsPUcT2Uc", LogType::Placeholder);
			cafeExportRegisterFunc(GetLastAuthenticationResultEx, "nn_act", "GetLastAuthenticationResultEx__Q2_2nn3actFUc", LogType::Placeholder);
			cafeExportRegisterFunc(GetHostServerSettingsEx, "nn_act", "GetHostServerSettings__Q2_2nn3actFP11ACTNnasTypeP10ACTNfsTypePUcUc", LogType::Placeholder);
			cafeExportRegisterFunc(AcquireAccountToken, "nn_act", "AcquireAccountToken__Q2_2nn3actFv", LogType::Placeholder);
			cafeExportRegisterFunc(Cancel, "nn_act", "Cancel__Q2_2nn3actFv", LogType::Placeholder);
			cafeExportRegisterFunc(Finalize, "nn_act", "Finalize__Q2_2nn3actFv", LogType::Placeholder);

			osLib_addFunction("nn_act", "AcquireEcServiceToken__Q2_2nn3actFPc", nnActExport_AcquireEcServiceToken);
			osLib_addFunction("nn_act", "AcquireNexServiceToken__Q2_2nn3actFP26ACTNexAuthenticationResultUi", nnActExport_AcquireNexServiceToken);
			osLib_addFunction("nn_act", "AcquireIndependentServiceToken__Q2_2nn3actFPcPCc", nnActExport_AcquireIndependentServiceToken);
			osLib_addFunction("nn_act", "AcquireIndependentServiceToken__Q2_2nn3actFPcPCcUibT4", nnActExport_AcquireIndependentServiceToken2);
			osLib_addFunction("nn_act", "AcquireIndependentServiceToken__Q2_2nn3actFPcPCcUi", nnActExport_AcquireIndependentServiceToken2);

			osLib_addFunction("nn_act", "AcquirePrincipalIdByAccountId__Q2_2nn3actFPUiPA17_CcUi", nnActExport_AcquirePrincipalIdByAccountId);

			cafeExportRegisterFunc(nn::act::GetErrorCode, "nn_act", "GetErrorCode__Q2_2nn3actFRCQ2_2nn6Result", LogType::Placeholder);

			// placeholders / incomplete implementations
			osLib_addFunction("nn_act", "HasNfsAccount__Q2_2nn3actFv", nnActExport_HasNfsAccount);
			osLib_addFunction("nn_act", "GetHostServerSettings__Q2_2nn3actFPcT1Uc", nnActExport_GetHostServerSettings);
			cafeExportRegisterFunc(nn::act::GetUtcOffset, "nn_act", "GetUtcOffset__Q2_2nn3actFv", LogType::Placeholder);
			cafeExportRegisterFunc(nn::act::GetUtcOffsetEx, "nn_act", "GetUtcOffsetEx__Q2_2nn3actFPLUc", LogType::Placeholder);

		};

	}s_COSnnActModule;

	COSModule* GetModule()
	{
		return &s_COSnnActModule;
	}
}




