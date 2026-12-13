#pragma once

// Deleting a user like the console's "Delete User": the account and everything that belongs to it. Nothing is erased:
// it is all moved into mlc01/cemu_deleted_users/<persistent ID>-<date and time>/ under its original relative path, so a
// user deleted by mistake can be put back by moving the folders back. Used by the nn_act delete call (User Settings)
// and by Cemu's account settings. Only the files are handled here; the running account list is iosu_act's job
namespace AccountDelete
{
	struct DataSummary
	{
		std::vector<uint64> titlesWithSaveData; // titles with a save folder of this user (usr/save/<title>/user/<id>)
		uint32 bossFolders = 0; // SpotPass data folders of this user
	};

	// what deleting the user would remove, for a confirmation message
	DataSummary GetDataSummary(uint32 persistentId);

	// Moves the account folder (account.dat with its Mii, the Mii images), the user's save data of every title, their
	// SpotPass data, their entry in each title's saveinfo.xml and their slot's system config files (s_acctNN.xml and
	// p_acctN.xml, found by the account's UUID) into the backup folder. The account folder goes first: if it can't be
	// moved nothing else is touched and false is returned. Everything is logged
	bool DeleteUserData(uint32 persistentId, const std::array<uint8, 16>& uuid, std::string& errorOut);
}
