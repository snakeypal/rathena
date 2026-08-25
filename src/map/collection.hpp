// Copyright (c) rAthena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#ifndef COLLECTION_HPP
#define COLLECTION_HPP

#include <memory>
#include <string>
#include <vector>

#include <common/cbasetypes.hpp>
#include <common/database.hpp>
#include <common/mmo.hpp>

class map_session_data;
struct script_code;

struct s_collection_item {
	t_itemid nameid;
	uint32 amount;
};

struct s_collection_entry {
	uint16 id;
	std::string name;
	std::string description;
	std::string reward;
	bool account_wide;
	bool mapflag_only;
	std::vector<s_collection_item> items;
	script_code* bonus_script;

	~s_collection_entry();
};

class CollectionDatabase : public TypesafeYamlDatabase<uint16, s_collection_entry> {
public:
	CollectionDatabase();

	const std::string getDefaultLocation() override;
	uint64 parseBodyNode(const ryml::NodeRef& node) override;
};

extern CollectionDatabase collection_db;

void do_init_collection(void);
void do_final_collection(void);

void collection_refresh(map_session_data* sd);
void collection_bonus_script(map_session_data* sd);

uint32 collection_get_deposited(map_session_data* sd, uint16 collection_id, t_itemid nameid);
int32 collection_deposit(map_session_data* sd, uint16 collection_id, t_itemid nameid, uint32 amount);
bool collection_is_complete(map_session_data* sd, uint16 collection_id);
int32 collection_refund(map_session_data* gm_sd, const char* target_name, const char* item_name, uint32 amount);
int32 collection_storage_open(map_session_data* sd, uint16 collection_id);
void collection_storage_add(map_session_data* sd, int32 inventory_index, int32 amount);
void collection_storage_get(map_session_data* sd, int32 storage_index, int32 amount, bool favorite = false);
void collection_storage_addfromcart(map_session_data* sd, int32 cart_index, int32 amount);
void collection_storage_gettocart(map_session_data* sd, int32 storage_index, int32 amount);
void collection_storage_close(map_session_data* sd);

#endif
