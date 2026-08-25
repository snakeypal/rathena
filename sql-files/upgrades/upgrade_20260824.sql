-- 2023-12-20+ clients use `char`.`body` as the visible job sprite id.
-- Older databases commonly have body 0/1 saved from the old alternate-style flag.
UPDATE `char`
SET `body` = `class`
WHERE `body` IN (0, 1)
	AND `body` <> `class`;
