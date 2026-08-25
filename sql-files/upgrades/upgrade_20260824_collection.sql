CREATE TABLE IF NOT EXISTS `collection_items` (
  `owner_type` tinyint(1) unsigned NOT NULL default '0',
  `owner_id` int(11) unsigned NOT NULL default '0',
  `collection_id` smallint(5) unsigned NOT NULL default '0',
  `nameid` int(10) unsigned NOT NULL default '0',
  `amount` int(11) unsigned NOT NULL default '0',
  PRIMARY KEY (`owner_type`,`owner_id`,`collection_id`,`nameid`)
) ENGINE=MyISAM;
