// Copyright (c) rAthena Dev Teams - Licensed under GNU GPL
// For more information, see LICENCE in the main folder

#include "collection.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include <common/showmsg.hpp>
#include <common/nullpo.hpp>
#include <common/sql.hpp>
#include <common/strlib.hpp>

#include "clif.hpp"
#include "itemdb.hpp"
#include "log.hpp"
#include "map.hpp"
#include "pc.hpp"
#include "script.hpp"
#include "status.hpp"
#include "storage.hpp"

CollectionDatabase collection_db;

s_collection_entry::~s_collection_entry()
{
	if (this->bonus_script)
		script_free_code(this->bonus_script);
}

CollectionDatabase::CollectionDatabase() : TypesafeYamlDatabase("COLLECTION_DB", 1)
{
}

const std::string CollectionDatabase::getDefaultLocation()
{
	return std::string(db_path) + "/collection.yml";
}

uint64 CollectionDatabase::parseBodyNode(const ryml::NodeRef& node)
{
	uint16 id;

	if (!this->asUInt16(node, "Id", id))
		return 0;

	std::shared_ptr<s_collection_entry> collection = this->find(id);
	bool exists = collection != nullptr;

	if (!exists) {
		collection = std::make_shared<s_collection_entry>();
		collection->id = id;
		collection->account_wide = false;
		collection->mapflag_only = false;
		collection->bonus_script = nullptr;
	}

	if (this->nodeExists(node, "Name")) {
		if (!this->asString(node, "Name", collection->name))
			return 0;
	} else if (!exists) {
		this->invalidWarning(node, "collection_parseBodyNode: Missing Name for collection %hu.\n", id);
		return 0;
	}

	if (this->nodeExists(node, "Description")) {
		if (!this->asString(node, "Description", collection->description))
			return 0;
	} else if (!exists) {
		collection->description.clear();
	}

	if (this->nodeExists(node, "Reward")) {
		if (!this->asString(node, "Reward", collection->reward))
			return 0;
	} else if (!exists) {
		collection->reward.clear();
	}

	if (this->nodeExists(node, "AccountWide") && !this->asBool(node, "AccountWide", collection->account_wide))
		return 0;

	if (this->nodeExists(node, "MapflagOnly") && !this->asBool(node, "MapflagOnly", collection->mapflag_only))
		return 0;

	if (this->nodeExists(node, "Items")) {
		collection->items.clear();

		for (const ryml::NodeRef& itemNode : node["Items"]) {
			std::string aegis_name;
			uint32 item_id = 0;
			uint32 amount;

			if (!this->asString(itemNode, "Item", aegis_name)) {
				if (!this->asUInt32(itemNode, "Item", item_id))
					return 0;
			}

			if (!this->asUInt32(itemNode, "Amount", amount))
				return 0;

			if (amount == 0) {
				this->invalidWarning(itemNode["Amount"], "collection_parseBodyNode: Amount must be higher than 0.\n");
				return 0;
			}

			std::shared_ptr<item_data> item = item_id > 0 ? item_db.find(item_id) : item_db.search_aegisname(aegis_name.c_str());

			if (item == nullptr) {
				if (item_id > 0)
					this->invalidWarning(itemNode["Item"], "collection_parseBodyNode: Unknown item %u.\n", item_id);
				else
					this->invalidWarning(itemNode["Item"], "collection_parseBodyNode: Unknown item %s.\n", aegis_name.c_str());
				return 0;
			}

			collection->items.push_back({ item->nameid, amount });
		}
	} else if (!exists) {
		this->invalidWarning(node, "collection_parseBodyNode: Missing Items for collection %hu.\n", id);
		return 0;
	}

	if (collection->items.empty()) {
		this->invalidWarning(node, "collection_parseBodyNode: Collection %hu has no items.\n", id);
		return 0;
	}

	if (this->nodeExists(node, "Bonus")) {
		std::string script;

		if (!this->asString(node, "Bonus", script))
			return 0;

		if (collection->bonus_script) {
			script_free_code(collection->bonus_script);
			collection->bonus_script = nullptr;
		}

		collection->bonus_script = parse_script(script.c_str(), this->getCurrentFile().c_str(), this->getLineNumber(node["Bonus"]), SCRIPT_IGNORE_EXTERNAL_BRACKETS);
	} else if (!exists) {
		collection->bonus_script = nullptr;
	}

	if (!exists)
		this->put(id, collection);

	return 1;
}

static uint8 collection_owner_type(const std::shared_ptr<s_collection_entry>& collection)
{
	return collection->account_wide ? 1 : 0;
}

static uint32 collection_owner_id(map_session_data* sd, const std::shared_ptr<s_collection_entry>& collection)
{
	return collection->account_wide ? sd->status.account_id : sd->status.char_id;
}

static const s_collection_item* collection_find_item(const std::shared_ptr<s_collection_entry>& collection, t_itemid nameid)
{
	for (const s_collection_item& item : collection->items) {
		if (item.nameid == nameid)
			return &item;
	}

	return nullptr;
}

static bool collection_find_incomplete_item(map_session_data* sd, t_itemid nameid, std::shared_ptr<s_collection_entry>& collection, const s_collection_item*& required)
{
	for (auto& pair : collection_db) {
		std::shared_ptr<s_collection_entry> entry = pair.second;
		const s_collection_item* item = collection_find_item(entry, nameid);

		if (item == nullptr)
			continue;

		if (collection_get_deposited(sd, entry->id, nameid) >= item->amount)
			continue;

		collection = entry;
		required = item;
		return true;
	}

	collection = nullptr;
	required = nullptr;
	return false;
}

uint32 collection_get_deposited(map_session_data* sd, uint16 collection_id, t_itemid nameid)
{
	nullpo_ret(sd);

	std::shared_ptr<s_collection_entry> collection = collection_db.find(collection_id);

	if (collection == nullptr)
		return 0;

	char* data = nullptr;
	uint32 amount = 0;

	if (Sql_Query(mmysql_handle, "SELECT `amount` FROM `collection_items` WHERE `owner_type` = '%u' AND `owner_id` = '%u' AND `collection_id` = '%hu' AND `nameid` = '%u'",
		collection_owner_type(collection), collection_owner_id(sd, collection), collection_id, nameid) != SQL_SUCCESS) {
		Sql_ShowDebug(mmysql_handle);
		return 0;
	}

	if (Sql_NextRow(mmysql_handle) == SQL_SUCCESS) {
		Sql_GetData(mmysql_handle, 0, &data, nullptr);
		amount = static_cast<uint32>(strtoul(data, nullptr, 10));
	}

	Sql_FreeResult(mmysql_handle);
	return amount;
}

bool collection_is_complete(map_session_data* sd, uint16 collection_id)
{
	nullpo_ret(sd);

	std::shared_ptr<s_collection_entry> collection = collection_db.find(collection_id);

	if (collection == nullptr)
		return false;

	for (const s_collection_item& item : collection->items) {
		if (collection_get_deposited(sd, collection_id, item.nameid) < item.amount)
			return false;
	}

	return true;
}

void collection_refresh(map_session_data* sd)
{
	nullpo_retv(sd);

	sd->collection_completed.clear();

	for (auto& pair : collection_db) {
		if (collection_is_complete(sd, pair.first))
			sd->collection_completed.push_back(pair.first);
	}

	sd->collection_loaded = true;
}

void collection_bonus_script(map_session_data* sd)
{
	nullpo_retv(sd);

	if (!sd->collection_loaded)
		collection_refresh(sd);

	for (uint16 id : sd->collection_completed) {
		std::shared_ptr<s_collection_entry> collection = collection_db.find(id);

		if (collection == nullptr || collection->bonus_script == nullptr)
			continue;

		if (collection->mapflag_only && map_getmapflag(sd->m, MF_COLLECTION_BONUS))
			continue;

		run_script(collection->bonus_script, 0, sd->id, 0);
	}
}

static uint32 collection_inventory_count(map_session_data* sd, t_itemid nameid)
{
	uint32 amount = 0;

	for (int32 i = 0; i < MAX_INVENTORY; i++) {
		if (sd->inventory.u.items_inventory[i].nameid == nameid && sd->inventory.u.items_inventory[i].equip == 0)
			amount += sd->inventory.u.items_inventory[i].amount;
	}

	return amount;
}

static bool collection_delete_inventory(map_session_data* sd, t_itemid nameid, uint32 amount)
{
	for (int32 i = 0; i < MAX_INVENTORY && amount > 0; i++) {
		if (sd->inventory.u.items_inventory[i].nameid != nameid || sd->inventory.u.items_inventory[i].equip != 0)
			continue;

		uint32 take = std::min<uint32>(amount, sd->inventory.u.items_inventory[i].amount);

		if (pc_delitem(sd, i, take, 0, 0, LOG_TYPE_SCRIPT) != 0)
			return false;

		amount -= take;
	}

	return amount == 0;
}

static uint32 collection_storage_display_amount(map_session_data* sd, uint16 collection_id, const s_collection_item& required)
{
	uint32 deposited = collection_get_deposited(sd, collection_id, required.nameid);

	if (deposited >= required.amount)
		return 1;

	return required.amount - deposited;
}

static void collection_storage_refresh_view(map_session_data* sd)
{
	nullpo_retv(sd);

	if (sd->state.storage_flag != 4)
		return;

	for (int32 i = 0; i < sd->collectionStorage.max_amount; i++) {
		if (sd->collectionStorage.u.items_storage[i].nameid != 0)
			clif_storageitemremoved(*sd, i, sd->collectionStorage.u.items_storage[i].amount);
	}

	memset(&sd->collectionStorage, 0, sizeof(sd->collectionStorage));

	sd->collectionStorage.type = TABLE_STORAGE;
	sd->collectionStorage.max_amount = MAX_STORAGE;
	sd->collectionStorage.state.put = 1;
	sd->collectionStorage.state.get = 0;

	int32 slot = 0;

	for (auto& pair : collection_db) {
		std::shared_ptr<s_collection_entry> collection = pair.second;

		if (sd->collection_storage_id != 0 && collection->id != sd->collection_storage_id)
			continue;

		for (const s_collection_item& required : collection->items) {
			if (slot >= MAX_STORAGE)
				break;

			if (collection_get_deposited(sd, collection->id, required.nameid) >= required.amount)
				continue;

			uint32 display_amount = collection_storage_display_amount(sd, collection->id, required);

			sd->collectionStorage.u.items_storage[slot].nameid = required.nameid;
			sd->collectionStorage.u.items_storage[slot].amount = display_amount;
			sd->collectionStorage.u.items_storage[slot].identify = 1;
			sd->collectionStorage.amount++;
			clif_storageitemadded(sd, &sd->collectionStorage.u.items_storage[slot], slot, display_amount);
			slot++;
		}
	}

	clif_updatestorageamount(*sd, sd->collectionStorage.amount, sd->collectionStorage.max_amount);
}

static bool collection_item_allowed_in_open_storage(map_session_data* sd, t_itemid nameid)
{
	if (sd->collection_storage_id == 0) {
		std::shared_ptr<s_collection_entry> collection;
		const s_collection_item* required = nullptr;

		return collection_find_incomplete_item(sd, nameid, collection, required);
	}

	std::shared_ptr<s_collection_entry> collection = collection_db.find(sd->collection_storage_id);

	if (collection == nullptr)
		return false;

	return collection_find_item(collection, nameid) != nullptr;
}

int32 collection_deposit(map_session_data* sd, uint16 collection_id, t_itemid nameid, uint32 amount)
{
	nullpo_ret(sd);

	if (collection_id == 0) {
		std::shared_ptr<s_collection_entry> collection;
		const s_collection_item* required = nullptr;

		if (!collection_find_incomplete_item(sd, nameid, collection, required))
			return 0;

		collection_id = collection->id;
	}

	std::shared_ptr<s_collection_entry> collection = collection_db.find(collection_id);

	if (collection == nullptr || amount == 0)
		return 0;

	const s_collection_item* required = collection_find_item(collection, nameid);

	if (required == nullptr)
		return 0;

	uint32 deposited = collection_get_deposited(sd, collection_id, nameid);

	if (deposited >= required->amount)
		return 0;

	uint32 need = required->amount - deposited;
	uint32 available = collection_inventory_count(sd, nameid);
	uint32 deposit_amount = std::min(amount, std::min(need, available));

	if (deposit_amount == 0)
		return 0;

	if (!collection_delete_inventory(sd, nameid, deposit_amount))
		return 0;

	if (Sql_Query(mmysql_handle,
		"INSERT INTO `collection_items` (`owner_type`, `owner_id`, `collection_id`, `nameid`, `amount`) VALUES ('%u', '%u', '%hu', '%u', '%u') "
		"ON DUPLICATE KEY UPDATE `amount` = `amount` + '%u'",
		collection_owner_type(collection), collection_owner_id(sd, collection), collection_id, nameid, deposit_amount, deposit_amount) != SQL_SUCCESS) {
		Sql_ShowDebug(mmysql_handle);
		return 0;
	}

	collection_refresh(sd);
	status_calc_pc(sd, SCO_FORCE);

	return static_cast<int32>(deposit_amount);
}

int32 collection_storage_open(map_session_data* sd, uint16 collection_id)
{
	nullpo_ret(sd);

	if (collection_id != 0 && collection_db.find(collection_id) == nullptr)
		return 1;

	if (sd->state.storage_flag)
		return 1;

	sd->state.storage_flag = 4;
	sd->collection_storage_id = collection_id;

	memset(&sd->collectionStorage, 0, sizeof(sd->collectionStorage));
	sd->collectionStorage.type = TABLE_STORAGE;
	sd->collectionStorage.max_amount = MAX_STORAGE;
	sd->collectionStorage.state.put = 1;
	sd->collectionStorage.state.get = 0;

	int32 slot = 0;

	for (auto& pair : collection_db) {
		std::shared_ptr<s_collection_entry> collection = pair.second;

		if (collection_id != 0 && collection->id != collection_id)
			continue;

		for (const s_collection_item& required : collection->items) {
			if (slot >= MAX_STORAGE)
				break;

			if (collection_get_deposited(sd, collection->id, required.nameid) >= required.amount)
				continue;

			uint32 display_amount = collection_storage_display_amount(sd, collection->id, required);

			sd->collectionStorage.u.items_storage[slot].nameid = required.nameid;
			sd->collectionStorage.u.items_storage[slot].amount = display_amount;
			sd->collectionStorage.u.items_storage[slot].identify = 1;
			sd->collectionStorage.amount++;
			slot++;
		}
	}

	clif_storagelist(sd, sd->collectionStorage.u.items_storage, ARRAYLENGTH(sd->collectionStorage.u.items_storage), "Collection");
	clif_updatestorageamount(*sd, sd->collectionStorage.amount, sd->collectionStorage.max_amount);

	return 0;
}

void collection_storage_add(map_session_data* sd, int32 inventory_index, int32 amount)
{
	nullpo_retv(sd);

	if (sd->state.storage_flag != 4)
		return;

	if (inventory_index < 0 || inventory_index >= MAX_INVENTORY || amount < 1)
		return;

	struct item& inventory_item = sd->inventory.u.items_inventory[inventory_index];

	if (inventory_item.nameid == 0 || inventory_item.equip != 0 || inventory_item.amount < amount)
		return;

	if (!collection_item_allowed_in_open_storage(sd, inventory_item.nameid)) {
		clif_displaymessage(sd->fd, "This item is not part of the selected collection.");
		clif_dropitem(*sd, inventory_index, 0);
		return;
	}

	int32 deposited = collection_deposit(sd, sd->collection_storage_id, inventory_item.nameid, amount);

	if (deposited <= 0) {
		clif_displaymessage(sd->fd, "This collection does not need more of that item.");
		clif_dropitem(*sd, inventory_index, 0);
		return;
	}

	collection_storage_refresh_view(sd);
}

void collection_storage_get(map_session_data* sd, int32 storage_index, int32 amount, bool favorite)
{
	nullpo_retv(sd);

	clif_displaymessage(sd->fd, "Collection deposits cannot be withdrawn. Ask a GM to refund a mistake.");
	clif_storageitemremoved(*sd, storage_index, 0);
}

void collection_storage_addfromcart(map_session_data* sd, int32 cart_index, int32 amount)
{
	nullpo_retv(sd);

	if (sd->state.storage_flag != 4)
		return;

	if (cart_index < 0 || cart_index >= MAX_CART || amount < 1)
		return;

	struct item& cart_item = sd->cart.u.items_cart[cart_index];

	if (cart_item.nameid == 0 || cart_item.amount < amount)
		return;

	if (!collection_item_allowed_in_open_storage(sd, cart_item.nameid)) {
		clif_displaymessage(sd->fd, "This item is not part of the selected collection.");
		clif_dropitem(*sd, cart_index, 0);
		return;
	}

	t_itemid nameid = cart_item.nameid;
	uint32 requested = amount;
	std::shared_ptr<s_collection_entry> collection = collection_db.find(sd->collection_storage_id);
	const s_collection_item* required = collection != nullptr ? collection_find_item(collection, nameid) : nullptr;

	if (sd->collection_storage_id == 0)
		collection_find_incomplete_item(sd, nameid, collection, required);

	uint32 deposited_before = collection != nullptr ? collection_get_deposited(sd, collection->id, nameid) : 0;

	if (required == nullptr || deposited_before >= required->amount) {
		clif_displaymessage(sd->fd, "This collection does not need more of that item.");
		clif_dropitem(*sd, cart_index, 0);
		return;
	}

	uint32 deposit_amount = std::min<uint32>(requested, required->amount - deposited_before);

	pc_cart_delitem(sd, cart_index, deposit_amount, 0, LOG_TYPE_SCRIPT);

	if (Sql_Query(mmysql_handle,
		"INSERT INTO `collection_items` (`owner_type`, `owner_id`, `collection_id`, `nameid`, `amount`) VALUES ('%u', '%u', '%hu', '%u', '%u') "
		"ON DUPLICATE KEY UPDATE `amount` = `amount` + '%u'",
		collection_owner_type(collection), collection_owner_id(sd, collection), collection->id, nameid, deposit_amount, deposit_amount) != SQL_SUCCESS) {
		Sql_ShowDebug(mmysql_handle);
		return;
	}

	collection_refresh(sd);
	status_calc_pc(sd, SCO_FORCE);
	collection_storage_refresh_view(sd);
}

void collection_storage_gettocart(map_session_data* sd, int32 storage_index, int32 amount)
{
	nullpo_retv(sd);

	clif_displaymessage(sd->fd, "Collection deposits cannot be withdrawn. Ask a GM to refund a mistake.");
	clif_storageitemremoved(*sd, storage_index, 0);
}

void collection_storage_close(map_session_data* sd)
{
	nullpo_retv(sd);

	if (sd->state.storage_flag == 4) {
		sd->state.storage_flag = 0;
		sd->collection_storage_id = 0;
		memset(&sd->collectionStorage, 0, sizeof(sd->collectionStorage));
		clif_storageclose(*sd);
	}
}

int32 collection_refund(map_session_data* gm_sd, const char* target_name, const char* item_name, uint32 amount)
{
	nullpo_ret(gm_sd);

	if (target_name == nullptr || item_name == nullptr || amount == 0)
		return 0;

	map_session_data* target_sd = map_nick2sd(target_name, true);

	if (target_sd == nullptr)
		target_sd = map_charid2sd(atoi(target_name));

	if (target_sd == nullptr) {
		clif_displaymessage(gm_sd->fd, "Player is not online.");
		return 0;
	}

	std::shared_ptr<item_data> item_data = item_db.searchname(item_name);

	if (item_data == nullptr)
		item_data = item_db.search_aegisname(item_name);

	if (item_data == nullptr && atoi(item_name) > 0)
		item_data = item_db.find(static_cast<t_itemid>(atoi(item_name)));

	if (item_data == nullptr) {
		clif_displaymessage(gm_sd->fd, "Unknown item.");
		return 0;
	}

	for (auto& pair : collection_db) {
		std::shared_ptr<s_collection_entry> collection = pair.second;

		if (collection_find_item(collection, item_data->nameid) == nullptr)
			continue;

		uint32 deposited = collection_get_deposited(target_sd, collection->id, item_data->nameid);

		if (deposited == 0)
			continue;

		uint32 refund_amount = std::min(amount, deposited);
		struct item item = {};

		item.nameid = item_data->nameid;
		item.identify = 1;

		if (pc_additem(target_sd, &item, refund_amount, LOG_TYPE_SCRIPT) != ADDITEM_SUCCESS) {
			clif_displaymessage(gm_sd->fd, "Refund failed because the target cannot receive the item.");
			return 0;
		}

		if (refund_amount == deposited) {
			if (Sql_Query(mmysql_handle, "DELETE FROM `collection_items` WHERE `owner_type` = '%u' AND `owner_id` = '%u' AND `collection_id` = '%hu' AND `nameid` = '%u'",
				collection_owner_type(collection), collection_owner_id(target_sd, collection), collection->id, item_data->nameid) != SQL_SUCCESS) {
				Sql_ShowDebug(mmysql_handle);
				return 0;
			}
		} else if (Sql_Query(mmysql_handle, "UPDATE `collection_items` SET `amount` = `amount` - '%u' WHERE `owner_type` = '%u' AND `owner_id` = '%u' AND `collection_id` = '%hu' AND `nameid` = '%u'",
			refund_amount, collection_owner_type(collection), collection_owner_id(target_sd, collection), collection->id, item_data->nameid) != SQL_SUCCESS) {
			Sql_ShowDebug(mmysql_handle);
			return 0;
		}

		collection_refresh(target_sd);
		status_calc_pc(target_sd, SCO_FORCE);

		char output[CHAT_SIZE_MAX];
		snprintf(output, sizeof(output), "Refunded %u %s from collection %s to %s.", refund_amount, item_data->name.c_str(), collection->name.c_str(), target_sd->status.name);
		clif_displaymessage(gm_sd->fd, output);
		return static_cast<int32>(refund_amount);
	}

	clif_displaymessage(gm_sd->fd, "The target has no deposited amount for that item.");
	return 0;
}

void do_init_collection(void)
{
	collection_db.load();
}

void do_final_collection(void)
{
	collection_db.clear();
}
