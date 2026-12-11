#include "Gameplay.hpp"
#include "../Utils/Il2CppHelper.hpp"
#include "../Variables/Variables.hpp"
#include <Windows.h>
#include <vector>
#include <string>
#include <chrono>
#include <iostream>
#include <fstream>
#include "../Backend/Backend.hpp"
#include "Esp.hpp"
#include "Aim.hpp"

namespace Gameplay
{
	// Finds a non-static field by the NAME OF ITS TYPE, so obfuscated field names don't matter.
	static uint32_t FindFieldOffsetByTypeName(const std::string& className, const char* typeName)
	{
		try
		{
			auto klass = Cache::GetClass(className);
			if (!klass) return 0;
			auto raw = (IL2CPP::IMPORT::Il2CppClass*)klass;

			void* iter = nullptr;
			while (auto field = IL2CPP::IMPORT::il2cpp_class_get_fields(raw, &iter))
			{
				if (IL2CPP::IMPORT::il2cpp_field_get_flags(field) & FIELD_ATTRIBUTE_STATIC) continue;
				auto type = IL2CPP::IMPORT::il2cpp_field_get_type(field);
				auto fc = IL2CPP::IMPORT::il2cpp_class_from_type(type);
				if (fc && fc->name && strcmp(fc->name, typeName) == 0)
					return (uint32_t)IL2CPP::IMPORT::il2cpp_field_get_offset(field);
			}
		}
		catch (...) {}
		return 0;
	}

	// Team check: the TeamController instance is captured when the game creates it, so nothing has to be searched for.
	namespace TeamController
	{
		void(*Awake_o)(IL2CPP::Object*) = nullptr;
		void(*OnDestroy_o)(IL2CPP::Object*) = nullptr;

		void Awake(IL2CPP::Object* instance)
		{
			Awake_o(instance);
			try { Esp::Team::OnAwake(instance); }
			catch (...) {}
		}

		void OnDestroy(IL2CPP::Object* instance)
		{
			try { Esp::Team::OnDestroy(instance); }
			catch (...) {}
			OnDestroy_o(instance);
		}

		void Init()
		{
			MakeAHookHerePls("TeamController", "Awake", Awake, (LPVOID*)&Awake_o);
			MakeAHookHerePls("TeamController", "OnDestroy", OnDestroy, (LPVOID*)&OnDestroy_o);
		}
	}

	// Silent aim: redirect the shot ray (Camera.ScreenPointToRay), see Aim.hpp.
	namespace ShotRay
	{
		void Init()
		{
			Esp::Unity::Api& api = Esp::Unity::Get();
			if (api.camScr2.fn) AttachHook(api.camScr2.fn, (LPVOID)Aim::Scr2, (LPVOID*)&Aim::g_scr2_o);
			if (api.camScr1.fn) AttachHook(api.camScr1.fn, (LPVOID)Aim::Scr1, (LPVOID*)&Aim::g_scr1_o);
			if (!api.camScr1.fn && !api.camScr2.fn) Logger::Info("SilentAim: Camera.ScreenPointToRay not found, silent aim unavailable");
		}
	}

	// Godmode: PlayerDamageable.ApplyDamage is skipped when the victim is my own player.
	// Every parameter after the float is forwarded untouched as a pointer-sized slot, so the obfuscated
	// parameter types don't matter (ints, enums, structs passed by pointer all fit in one slot).
	namespace Godmode
	{
		void(*ApplyDamage_o)(void*, float, void*, void*, void*, void*, void*, void*, void*, void*, void*) = nullptr;

		void ApplyDamage(void* self, float dmg, void* a2, void* a3, void* a4, void* a5, void* a6, void* a7, void* a8, void* a9, void* mi)
		{
			if (Variables::Gameplay::m_bGodmode && self && Esp::Team::g_local)
			{
				// PlayerDamageable holds the Player_move_c it belongs to (obfuscated name, readable type).
				static uint32_t pmOff = FindFieldOffsetByTypeName("PlayerDamageable", "Player_move_c");
				if (pmOff)
				{
					void* victim = *reinterpret_cast<void**>((uint64_t)self + pmOff);
					if (victim && victim == Esp::Team::g_local)
						return; // my player takes no damage
				}
			}
			ApplyDamage_o(self, dmg, a2, a3, a4, a5, a6, a7, a8, a9, mi);
		}

		void Init()
		{
			MakeAHookHerePls("PlayerDamageable", "ApplyDamage", ApplyDamage, (LPVOID*)&ApplyDamage_o);
		}
	}

	// Triggerbot: the game paints the crosshair red while an enemy is under it. When that happens, hold the
	// left mouse button for a moment. The clicking itself happens in Step(), once per frame, from my own player's Update.
	namespace Triggerbot
	{
		inline void(*SetColor_o)(void*, Esp::Unity::Color, void*) = nullptr;
		inline std::atomic<ULONGLONG> g_until{ 0 };
		inline std::atomic<bool> g_down{ false };

		inline void SetCrosshairColor(void* self, Esp::Unity::Color c, void* mi)
		{
			if (Variables::Aim::m_bTriggerbot)
			{
				// Diagnostic: the first colors it sees, to confirm "red" is what this build uses.
				static int diag = 0;
				if (diag < 8) { diag++; Logger::Info("Triggerbot: crosshair color ({}, {}, {})", c.r, c.g, c.b); }

				if (c.r > 0.9f && c.g < 0.2f && c.b < 0.2f)
					g_until = GetTickCount64() + 60;
			}
			SetColor_o(self, c, mi);
		}

		inline void Step()
		{
			const bool want = Variables::Aim::m_bTriggerbot
				&& GetTickCount64() < g_until.load()
				&& !Esp::g_menuOpen.load()
				&& Aim::GameHasFocus();

			if (want && !g_down.load()) { mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0); g_down = true; }
			else if (!want && g_down.exchange(false)) mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
		}

		// Called from the render hook, so the button is released even when my player's Update stops.
		inline void ReleaseIfStale()
		{
			// 100 ms past the hold window means Step() should have released already.
			if (GetTickCount64() >= g_until.load() + 100 && g_down.exchange(false))
				mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
		}

		inline void Init()
		{
			MakeAHookHerePls("AimCrosshairController", "SetCrosshairColor", SetCrosshairColor, (LPVOID*)&SetColor_o);
		}
	}
	extern "C" void ReleaseStaleTrigger() { Triggerbot::ReleaseIfStale(); }

	// ------------------------------------------------------------------------------------------------
	// Movement: superspeed, superjump, infinite jump. All three live on FirstPersonControlSharp, reached
	// the same way infinite jetpack already reaches it -- through WeaponSounds's FirstPersonControlSharp
	// field, validated against g_local via _moveC. The caller (WeaponSounds::Update) resolves and
	// validates fpc once; Step() just uses it.
	// ------------------------------------------------------------------------------------------------
	namespace Movement
	{
		// CharacterController is a plain UnityEngine component (UnityEngine.PhysicsModule), not
		// obfuscated -- its methods resolve by name like anything else in Esp::Unity, no offsets needed
		// for the methods themselves, only for the field that holds the instance.
		inline Esp::Unity::Method s_ccMove;
		inline bool s_ccTried = false;

		inline void ResolveCharacterControllerApi()
		{
			if (s_ccTried) return;
			s_ccTried = true;
			void* ccClass = Esp::Unity::FindClass("UnityEngine.PhysicsModule", "UnityEngine", "CharacterController");
			if (!ccClass)
			{
				Logger::Info("Movement: UnityEngine.CharacterController class not found, infinite jump unavailable");
				return;
			}
			s_ccMove = Esp::Unity::FindMethod(ccClass, "Move", 1);
			if (!s_ccMove.fn)
				Logger::Info("Movement: CharacterController.Move not found, infinite jump unavailable");
		}

		// fpc is the local player's FirstPersonControlSharp, already resolved and validated by the caller.
		// Runs every WeaponSounds::Update, i.e. every rendered frame while I hold a weapon.
		inline void Step(void* fpc)
		{
			static uint32_t ccOff = FindFieldOffsetByTypeName("FirstPersonControlSharp", "CharacterController");

			// Superspeed: confirmed public property, resolved by name -- same technique as any other
			// FindMethod call in this codebase, no offset involved.
			if (Variables::Gameplay::m_bSuperSpeed)
			{
				static Esp::Unity::Method setSpeed;
				static bool tried = false;
				if (!tried)
				{
					tried = true;
					void* fpcClass = Esp::Unity::FindClass("Assembly-CSharp", "", "FirstPersonControlSharp");
					setSpeed = Esp::Unity::FindMethod(fpcClass, "set_MoveSpeedMultiplier", 1);
					if (!setSpeed.fn)
						Logger::Info("Movement: FirstPersonControlSharp.set_MoveSpeedMultiplier not found, superspeed unavailable");
				}
				if (setSpeed.fn)
					((void(*)(void*, float, void*))setSpeed.fn)(fpc, Variables::Gameplay::m_fSuperSpeedMultiplier, setSpeed.mi);
			}

			// Superjump: confirmed field, written directly. UNCALIBRATED above 1.0 -- there's no confirmed
			// ceiling on this multiplier in the dump, and it hasn't been tested live past the default.
			if (Variables::Gameplay::m_bSuperJump)
			{
				static uint64_t jumpMulOff = GET_FIELDOFFSET("FirstPersonControlSharp", "jumpUpMultiplier");
				if (jumpMulOff)
					*reinterpret_cast<float*>((uint64_t)fpc + jumpMulOff) = Variables::Gameplay::m_fSuperJumpMultiplier;
			}

			// Infinite jump: bypasses the game's own jump state entirely -- isDoubleJump is a real double
			// jump, not an unlimited one, and this build's isGrounded getters belong to unrelated classes
			// (ThirdPersonAnimationWrapper, a separate UnityEngine wrapper), not to this CharacterController.
			// Instead of reading any of that, this calls CharacterController.Move() with an upward vector
			// on every fresh press of the jump key, same idea as a Roblox velocity-injection jump: the
			// engine's own jump counter and grounded check never get consulted, so there's nothing for
			// either to block.
			// UNCALIBRATED: m_fInfiniteJumpForce is a raw Move() displacement per press, in world units,
			// not a velocity -- there's no confirmed jump-velocity constant in the dump to match it to.
			if (Variables::Gameplay::m_bInfiniteJump)
			{
				ResolveCharacterControllerApi();
				if (s_ccMove.fn && ccOff)
				{
					void* cc = *reinterpret_cast<void**>((uint64_t)fpc + ccOff);
					if (cc)
					{
						static bool keyWasDown = false;
						const bool keyDown = (GetAsyncKeyState(VK_SPACE) & 0x8000) != 0;
						if (keyDown && !keyWasDown)
						{
							IL2CPP::Vector3 up{ 0.0f, Variables::Gameplay::m_fInfiniteJumpForce, 0.0f };
							((int32_t(*)(void*, IL2CPP::Vector3, void*))s_ccMove.fn)(cc, up, s_ccMove.mi);
						}
						keyWasDown = keyDown;
					}
				}
			}
		}
	}

	namespace Player_move_c
	{
		void(*Update_o)(IL2CPP::Object*) = nullptr;
		void Update(IL2CPP::Object* instance)
		{
			Esp::Collect(instance); // runs on the game's main thread, stores screen positions for the ESP / aim
			if (instance && instance == Esp::Team::g_local)
			{
				Aim::Step();        // my own player only, so the aimbot runs once per frame
				Triggerbot::Step();

				// Infinite ammo: refill the backpack ammo (the clip counter is obfuscated and not touched).
				if (Variables::Gameplay::m_bInfiniteAmmo)
				{
					static int tick = 0;
					static bool tried = false;
					static void(*maxAmmo)(IL2CPP::Object*) = nullptr;
					if (!tried)
					{
						tried = true;
						try { maxAmmo = (void(*)(IL2CPP::Object*))GetMethodPointer("Player_move_c", "MaxBackpackAmmo"); }
						catch (...) { Logger::Info("InfiniteAmmo: Player_move_c.MaxBackpackAmmo not found"); }
					}
					if (maxAmmo && (++tick % 30) == 0)
					{
						try { maxAmmo(instance); }
						catch (...) {}
					}
				}
			}
			Update_o(instance);
		}
		void Init()
		{
			MakeAHookHerePls("Player_move_c", "Update", Update, (LPVOID*)&Update_o);

			// Optional extras. If one of them can't be hooked the rest keeps working.
			try { TeamController::Init(); }
			catch (...) { Logger::Info("TeamCheck: could not hook TeamController, the team check is unavailable"); }

			try { ShotRay::Init(); }
			catch (...) { Logger::Info("SilentAim: could not hook the shot ray, silent aim is unavailable"); }

			try { Godmode::Init(); }
			catch (...) { Logger::Info("Godmode: could not hook PlayerDamageable.ApplyDamage, godmode is unavailable"); }

			try { Triggerbot::Init(); }
			catch (...) { Logger::Info("Triggerbot: could not hook AimCrosshairController.SetCrosshairColor, triggerbot is unavailable"); }
		}
	}

	namespace WeaponSounds
	{
		void(*Update_o)(IL2CPP::Object*) = nullptr;

		// Writes a value into a field of the WeaponSounds instance. Does nothing if the offset lookup failed (0).
		template<typename T>
		static inline void WriteField(IL2CPP::Object* instance, uint64_t offset, T value)
		{
			if (offset)
				*reinterpret_cast<T*>((uint64_t)instance + offset) = value;
		}

		void Update(IL2CPP::Object* instance)
		{
			if (instance)
			{
				// Offsets are looked up once by field name. Only fields confirmed to exist in the running build are used.
				static uint64_t railgunOff = GET_FIELDOFFSET("WeaponSounds", "railgun");
				static uint64_t bazookaOff = GET_FIELDOFFSET("WeaponSounds", "bazooka");
				static uint64_t isShotGunOff = GET_FIELDOFFSET("WeaponSounds", "isShotGun");
				static uint64_t bulletExplodeOff = GET_FIELDOFFSET("WeaponSounds", "bulletExplode");
				static uint64_t shootDelayOff = GET_FIELDOFFSET("WeaponSounds", "shootDelay");
				static uint64_t bulletDelayOff = GET_FIELDOFFSET("WeaponSounds", "bulletDelay");

				if (Variables::Gameplay::m_bRailgun)          WriteField<bool>(instance, railgunOff, true);
				if (Variables::Gameplay::m_bBazooka)          WriteField<bool>(instance, bazookaOff, true);
				if (Variables::Gameplay::m_bShotgun)          WriteField<bool>(instance, isShotGunOff, true);
				if (Variables::Gameplay::m_bExplodingBullets) WriteField<bool>(instance, bulletExplodeOff, true);

				// FirstPersonControlSharp chain, shared by infinite jetpack, superspeed, superjump, infinite
				// jump. Resolved and validated once per call; every feature below is a no-op if fpc doesn't
				// resolve to MY player this frame.
				if (Variables::Gameplay::m_bInfiniteJetpack || Variables::Gameplay::m_bSuperSpeed ||
					Variables::Gameplay::m_bSuperJump || Variables::Gameplay::m_bInfiniteJump)
				{
					static uint32_t fpcOff = FindFieldOffsetByTypeName("WeaponSounds", "FirstPersonControlSharp");
					static uint64_t moveCOff = GET_FIELDOFFSET("FirstPersonControlSharp", "_moveC");

					if (fpcOff && moveCOff)
					{
						void* fpc = *reinterpret_cast<void**>((uint64_t)instance + fpcOff);
						if (fpc)
						{
							void* moveC = *reinterpret_cast<void**>((uint64_t)fpc + moveCOff);
							if (moveC && moveC == (void*)Esp::Team::g_local)   // only my own player
							{
								if (Variables::Gameplay::m_bInfiniteJetpack)
								{
									static uint64_t jetpackModOff = GET_FIELDOFFSET("FirstPersonControlSharp", "jetpackUsingDurationModifier");
									if (jetpackModOff)
										*reinterpret_cast<float*>((uint64_t)fpc + jetpackModOff) = 0.0f;
								}

								Movement::Step(fpc);
							}
						}
					}
				}
			}
			Update_o(instance);
		}

		void Init()
		{
			MakeAHookHerePls("WeaponSounds", "Update", Update, (LPVOID*)&Update_o);
		}
	}

	namespace WeaponContainer
	{
		void(*Awake_o)(IL2CPP::Object*) = nullptr;

		template<typename T>
		static inline T ReadField(IL2CPP::Object* instance, uint64_t offset, T fallback)
		{
			return offset ? *reinterpret_cast<T*>((uint64_t)instance + offset) : fallback;
		}
		template<typename T>
		static inline void WriteField(IL2CPP::Object* instance, uint64_t offset, T value)
		{
			if (offset)
				*reinterpret_cast<T*>((uint64_t)instance + offset) = value;
		}

		// Runs once per weapon object when it is created. The original runs first, then we override the
		// container's own copies of the values. Toggle first, then switch weapon / respawn so a new one is created.
		void Awake(IL2CPP::Object* instance)
		{
			Awake_o(instance);
			if (!instance) return;

			// WeaponContainer lives in namespace NewWeaponSystem, not the global namespace.
			static uint64_t lengthShotOff = GET_FIELDOFFSET_NS("WeaponContainer", "lengthShot", "NewWeaponSystem");   // float
			static uint64_t bulletDelayOff = GET_FIELDOFFSET_NS("WeaponContainer", "bulletDelay", "NewWeaponSystem");  // float
		}


		// Marks "a shot is being fired" while the original Fire runs, so the shot-ray redirect (silent aim) knows.
		void(*Fire_o)(IL2CPP::Object*) = nullptr;
		void Fire(IL2CPP::Object* instance)
		{
			Aim::g_inFire = true;
			try { Fire_o(instance); }
			catch (...) { Aim::g_inFire = false; throw; }
			Aim::g_inFire = false;
		}

		void Init()
		{
			// WeaponContainer lives in namespace NewWeaponSystem, not the global namespace.
			try { MakeAHookHerePls("WeaponContainer", "Awake", Awake, (LPVOID*)&Awake_o, "Assembly-CSharp.dll", "NewWeaponSystem"); }
			catch (...) { Logger::Info("WeaponContainer: could not hook Awake, fire rate experiment is unavailable"); }

			try { MakeAHookHerePls("WeaponContainer", "Fire", Fire, (LPVOID*)&Fire_o, "Assembly-CSharp.dll", "NewWeaponSystem"); }
			catch (...) { Logger::Info("SilentAim: could not hook WeaponContainer.Fire, firing is detected by the mouse button only"); }
		}
	}

	namespace System_String
	{
		IL2CPP::String* (*Concat_o)(IL2CPP::String*, IL2CPP::String*, IL2CPP::String*, IL2CPP::String*) = nullptr;

		std::string GenerateSpam(const std::string& message, int maxCharsPerLine, int verticalRepeats)
		{
			if (message.empty()) return "";

			std::string result = "";
			int messageLength = static_cast<int>(message.length());

			for (int v = 0; v < verticalRepeats; v++)
			{
				int charstest6 = 0;
				while (charstest6 + messageLength <= maxCharsPerLine)
				{
					result += message;
					charstest6 += messageLength;
				}
				result += "\n";
			}
			return result;
		}

		IL2CPP::String* Concat(IL2CPP::String* str0, IL2CPP::String* str1, IL2CPP::String* str2, IL2CPP::String* str3)
		{
			if (str1)
			{
				auto rawStr1 = (IL2CPP::IMPORT::Il2CppString*)str1;
				const auto* chars1 = IL2CPP::IMPORT::il2cpp_string_chars(rawStr1);
				if (chars1)
				{
					std::wstring wstr1(reinterpret_cast<const wchar_t*>(chars1));
					std::string username(wstr1.begin(), wstr1.end());

					if (username == Variables::Miscellaneous::m_sPlayerUsername)
					{
						std::string s0 = "";
						if (str0)
						{
							auto rawStr0 = (IL2CPP::IMPORT::Il2CppString*)str0;
							const auto* chars0 = IL2CPP::IMPORT::il2cpp_string_chars(rawStr0);
							if (chars0)
							{
								std::wstring wstr0(reinterpret_cast<const wchar_t*>(chars0));
								s0 = std::string(wstr0.begin(), wstr0.end());
							}
						}

						std::string s1 = username;

						std::string s2 = "";
						if (str2)
						{
							auto rawStr2 = (IL2CPP::IMPORT::Il2CppString*)str2;
							const auto* chars2 = IL2CPP::IMPORT::il2cpp_string_chars(rawStr2);
							if (chars2)
							{
								std::wstring wstr2(reinterpret_cast<const wchar_t*>(chars2));
								s2 = std::string(wstr2.begin(), wstr2.end());
							}
						}

						std::string s3 = "";
						if (str3)
						{
							auto rawStr3 = (IL2CPP::IMPORT::Il2CppString*)str3;
							const auto* chars3 = IL2CPP::IMPORT::il2cpp_string_chars(rawStr3);
							if (chars3)
							{
								std::wstring wstr3(reinterpret_cast<const wchar_t*>(chars3));
								s3 = std::string(wstr3.begin(), wstr3.end());
							}
						}

						std::string string0 = s0;
						std::string string1 = s1;
						std::string string2 = s2;
						std::string string3 = s3;

						if (Variables::Miscellaneous::m_bChatFullScreen)
						{
							int maxCharsPerLine = 145;
							int verticalLines = 50;
							std::string spamText = GenerateSpam(s3, maxCharsPerLine, verticalLines);
							string0 = spamText + s0;
							string3 = spamText;
						}
						else if (Variables::Miscellaneous::m_bChatSpam)
						{
							string0 = "[DEVELOPER] | < ";
							string1 = s1;
							string2 = " > | ";
							string3 = s3;
						}
						str0 = (IL2CPP::String*)IL2CPP::IMPORT::il2cpp_string_new(string0.c_str());
						str1 = (IL2CPP::String*)IL2CPP::IMPORT::il2cpp_string_new(string1.c_str());
						str2 = (IL2CPP::String*)IL2CPP::IMPORT::il2cpp_string_new(string2.c_str());
						str3 = (IL2CPP::String*)IL2CPP::IMPORT::il2cpp_string_new(string3.c_str());
					}
				}
			}

			return Concat_o(str0, str1, str2, str3);
		}

		void Init()
		{
			MakeAHookHereButMappedPls("String", 0x5B, Concat, (LPVOID*)&Concat_o);
		}
	}
}