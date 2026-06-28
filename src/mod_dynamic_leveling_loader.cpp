/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license: https://github.com/azerothcore/azerothcore-wotlk/blob/master/LICENSE-AGPL3
 */

// From SC
void AddDynamicLevelingConfigScripts();
void AddDynamicLevelingScalingScripts();
void AddDynamicLevelingDamageScripts();
void AddDynamicLevelingDisplayScripts();
void AddDynamicLevelingQuestScripts();

// Add all
void Addmod_dynamic_levelingScripts()
{
    AddDynamicLevelingConfigScripts();
    AddDynamicLevelingScalingScripts();
    AddDynamicLevelingDamageScripts();
    AddDynamicLevelingDisplayScripts();
    AddDynamicLevelingQuestScripts();
}

