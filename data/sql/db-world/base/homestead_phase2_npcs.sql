-- Soulcore 7.x Personal Homestead (Map 169) Phase 2 Functional NPCs
-- Safe custom entry range: 990250..990252 (verified free in acore_world.creature_template)
-- Uses stock 3.3.5a CreatureDisplayIDs (zero client MPQ patch required):
--   990250 -> 31957 (Celestial Steed, overridden dynamically per placed mount spell)
--   990251 -> 25947 (Archmage Celindra, Dalaran arcane steward)
--   990252 -> 26373 (Chronicler/Innkeeper visual)

DELETE FROM `creature_template` WHERE `entry` BETWEEN 990250 AND 990252;
INSERT INTO `creature_template` (
  `entry`, `name`, `subname`, `gossip_menu_id`, `minlevel`, `maxlevel`, `exp`, `faction`, `npcflag`,
  `speed_walk`, `speed_run`, `speed_swim`, `speed_flight`, `detection_range`,
  `rank`, `dmgschool`, `DamageModifier`, `BaseAttackTime`, `RangeAttackTime`, `BaseVariance`, `RangeVariance`,
  `unit_class`, `unit_flags`, `unit_flags2`, `dynamicflags`, `family`, `type`, `type_flags`,
  `AIName`, `MovementType`, `HoverHeight`, `HealthModifier`, `ManaModifier`, `ArmorModifier`, `ExperienceModifier`,
  `RacialLeader`, `movementId`, `RegenHealth`, `CreatureImmunitiesId`, `flags_extra`, `ScriptName`, `VerifiedBuild`
) VALUES
(990250, '星穹坐骑展示', '战团珍藏坐骑', 990250, 80, 80, 2, 35, 1, 1, 1.14286, 1, 1, 20, 0, 0, 1, 2000, 2000, 1, 1, 1, 0, 2048, 0, 0, 1, 0, '', 0, 1, 1, 1, 1, 1, 0, 0, 1, 0, 0, 'npc_homestead_mount_display', 12340),
(990251, '星穹传送使', '领地传送枢纽', 990251, 80, 80, 2, 35, 1, 1, 1.14286, 1, 1, 20, 0, 0, 1, 2000, 2000, 1, 1, 1, 0, 2048, 0, 0, 7, 0, '', 0, 1, 1, 1, 1, 1, 0, 0, 1, 0, 0, 'npc_homestead_portal_stone', 12340),
(990252, '领地留言执事', '访客簿与热门榜', 990252, 80, 80, 2, 35, 1, 1, 1.14286, 1, 1, 20, 0, 0, 1, 2000, 2000, 1, 1, 1, 0, 2048, 0, 0, 7, 0, '', 0, 1, 1, 1, 1, 1, 0, 0, 1, 0, 0, 'npc_homestead_guestbook', 12340);

DELETE FROM `creature_template_model` WHERE `CreatureID` BETWEEN 990250 AND 990252;
INSERT INTO `creature_template_model` (`CreatureID`, `Idx`, `CreatureDisplayID`, `DisplayScale`, `Probability`, `VerifiedBuild`) VALUES
(990250, 0, 31957, 1, 1, 12340),
(990251, 0, 25947, 1, 1, 12340),
(990252, 0, 26373, 1, 1, 12340);

DELETE FROM `npc_text` WHERE `ID` BETWEEN 990250 AND 990252;
INSERT INTO `npc_text` (`ID`, `text0_0`, `text0_1`, `VerifiedBuild`) VALUES
(990250, '这匹坐骑正静静守护着你的星穹庄园。主人可以调整它的展示大小，或者随时收起更换其他坐骑。', '这匹坐骑正静静守护着你的星穹庄园。主人可以调整它的展示大小，或者随时收起更换其他坐骑。', 12340),
(990251, '星穹传送法阵已经就绪！你想前往哪座主城或秘境？', '星穹传送法阵已经就绪！你想前往哪座主城或秘境？', 12340),
(990252, '欢迎来到领地访客簿！你可以在此查看留言、为家园点赞，或拜访全服最受欢迎的热门家园。', '欢迎来到领地访客簿！你可以在此查看留言、为家园点赞，或拜访全服最受欢迎的热门家园。', 12340);
