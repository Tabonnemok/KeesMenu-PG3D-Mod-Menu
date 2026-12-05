#include "Cheat.hpp"

#include "Backend/Backend.hpp"
#include "Utils/Hooks.hpp"
#include "Utils/Il2CppHelper.hpp"

#include "Game/Data/Indexes.hpp"
#include "Game/Data/Patterns.hpp"
#include "Game/Data/Structs.hpp"

#include "Game/Pointers/Pointers.hpp"

#include "Game/Gameplay.hpp"
#include "Game/Global.hpp"

#include <filesystem>
#include <fstream>
#include <Windows.h>

namespace Cheat
{
    // Set to true one at a time, rebuild, and test after each
    constexpr bool STAGE_1_POINTERS = true;   // Patterns + Pointers
    constexpr bool STAGE_2_GLOBAL = false;  // PixelTime
    constexpr bool STAGE_3_GAMEPLAY = true;  // System_String, WeaponSounds, Player_move_c

    void Init()
    {
        IL2CPP::INIT();
        Logger::Info("Initializing hooks...");

        if (STAGE_1_POINTERS)
        {
            Patterns::Init();
            Logger::Info("Patterns::Init done");

            // Pointers::Init();   // uncomment after Patterns survives

            Logger::Info("Stage 1 done");
        }
        if (STAGE_3_GAMEPLAY)
        {
           // Gameplay::System_String::Init();
            Gameplay::Player_move_c::Init();
            Gameplay::WeaponSounds::Init();
            Gameplay::WeaponContainer::Init();
            Logger::Info("Stage 2 done");
        }

        Logger::Info("Hooks initialized!");
        ImGui::InsertNotification({ ImGuiToastType::Info, 12000, "Kees Loaded, press RCTRL to open/close menu" });
    }
}