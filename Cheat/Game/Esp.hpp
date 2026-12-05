#pragma once
// ESP + chams + team check.
// Everything that touches Unity objects runs on the game's main thread (from the Player_move_c.Update hook via Esp::Collect).
// The ImGui render hook only reads plain numbers (Esp::Draw).

#include <Windows.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <mutex>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ImGui/imgui.hpp>
#include "../Utils/Il2CppHelper.hpp"
#include "../Variables/Variables.hpp"

namespace Esp
{
	struct Entry
	{
		float minX, minY, maxX, maxY; // screen rect in Unity coords (origin bottom-left, camera pixels)
		float depth;                  // distance along camera forward, world units
		float camW, camH;             // camera pixel size, used to scale to the ImGui display
		ULONGLONG time;               // last update (ms)
		bool mate;                    // positively found in my team (only known when a team check is on)
		bool hasAim;                  // aimX/aimY/aimWorld are valid
		float aimX, aimY;             // screen position of the aim point (Unity coords)
		IL2CPP::Vector3 aimWorld;     // world position of the aim point (head)
	};

	inline std::unordered_map<void*, Entry> g_entries;
	inline std::mutex g_lock;
	inline std::atomic<float> g_dispW{ 0.0f }, g_dispH{ 0.0f }; // ImGui display size, written by Draw, read by the aim code
	inline std::atomic<bool> g_menuOpen{ false };               // written by Draw, read by the aim code

	namespace Unity
	{
		// Everything is resolved by name through the il2cpp exports, so nothing depends on indices or fixed offsets.
		struct Method { void* fn = nullptr; void* mi = nullptr; };
		struct Bounds { IL2CPP::Vector3 center; IL2CPP::Vector3 extents; };
		struct Color { float r, g, b, a; };
		struct Quat { float x, y, z, w; };

		inline void* GetExport(const char* name)
		{
			HMODULE m = GetModuleHandleA("GameAssembly.dll");
			return m ? (void*)GetProcAddress(m, name) : nullptr;
		}

		inline void* FindClass(const char* assembly, const char* ns, const char* name)
		{
			using DomainGet = void* (*)();
			using AsmOpen = void* (*)(void*, const char*);
			using AsmImage = void* (*)(void*);
			using ClassFromName = void* (*)(void*, const char*, const char*);

			auto domainGet = (DomainGet)GetExport("il2cpp_domain_get");
			auto asmOpen = (AsmOpen)GetExport("il2cpp_domain_assembly_open");
			auto asmImage = (AsmImage)GetExport("il2cpp_assembly_get_image");
			auto classFromName = (ClassFromName)GetExport("il2cpp_class_from_name");
			if (!domainGet || !asmOpen || !asmImage || !classFromName) return nullptr;

			void* domain = domainGet();
			if (!domain) return nullptr;
			void* asmb = asmOpen(domain, assembly);
			if (!asmb) return nullptr;
			void* image = asmImage(asmb);
			if (!image) return nullptr;
			return classFromName(image, ns, name);
		}

		// By name and argument count. Fine when the combination is unique.
		inline Method FindMethod(void* klass, const char* name, int argc)
		{
			using GetMethodFn = void* (*)(void*, const char*, int);
			static GetMethodFn getMethod = (GetMethodFn)GetExport("il2cpp_class_get_method_from_name");
			Method m;
			if (!getMethod || !klass) return m;
			m.mi = getMethod(klass, name, argc);
			if (m.mi) m.fn = *reinterpret_cast<void**>(m.mi); // MethodInfo::methodPointer is the first member
			return m;
		}

		// For overloads that share a name and argument count: picks the one whose first parameter has the given
		// il2cpp type code (0x0e = string, 0x12 = class such as System.Type). Generic methods have no code and are skipped.
		inline Method FindMethodFirstParam(void* klass, const char* name, int argc, int firstParamType)
		{
			using GetMethodsFn = void* (*)(void*, void**);
			using GetNameFn = const char* (*)(void*);
			using ParamCountFn = uint32_t(*)(void*);
			using GetParamFn = void* (*)(void*, uint32_t);
			using TypeGetTypeFn = int (*)(void*);

			static auto getMethods = (GetMethodsFn)GetExport("il2cpp_class_get_methods");
			static auto getName = (GetNameFn)GetExport("il2cpp_method_get_name");
			static auto paramCount = (ParamCountFn)GetExport("il2cpp_method_get_param_count");
			static auto getParam = (GetParamFn)GetExport("il2cpp_method_get_param");
			static auto typeGetType = (TypeGetTypeFn)GetExport("il2cpp_type_get_type");

			Method res;
			if (!klass || !getMethods || !getName || !paramCount || !getParam || !typeGetType) return res;

			void* iter = nullptr;
			while (void* m = getMethods(klass, &iter))
			{
				const char* n = getName(m);
				if (!n || std::strcmp(n, name) != 0) continue;
				if ((int)paramCount(m) != argc) continue;
				void* t = getParam(m, 0);
				if (t && typeGetType(t) == firstParamType && *reinterpret_cast<void**>(m) != nullptr)
				{
					res.mi = m;
					res.fn = *reinterpret_cast<void**>(m);
					break;
				}
			}
			return res;
		}

		inline Method FindMethodStringArg(void* klass, const char* name, int argc)
		{
			return FindMethodFirstParam(klass, name, argc, 0x0e);
		}

		struct Api
		{
			bool tried = false;
			bool ok = false;        // camera + transform: enough for ESP
			bool boundsOk = false;  // collider bounds (accurate boxes)
			bool chamsOk = false;   // everything chams needs
			bool teamOk = false;    // everything the team check needs
			bool aimOk = false;     // everything aimbot / silent aim need

			Method camMain, camW2S, camPixW, camPixH, trPos, pvIsMine;
			Method colBounds;
			Method compGetTransform, trGetRot, trSetRot;
			Method objAlive;
			Method camScr1, camScr2;   // Camera.ScreenPointToRay(Vector3) and (Vector3, eye): the shot ray for silent aim
			Method shaderFind, matGetShader, matSetShader, matGetColor, matSetColor, matSetInt, matSetQueue, rendGetMaterials;

			using StringNewFn = void* (*)(const char*);
			using GcNewFn = uint32_t(*)(void*, int);
			using GcGetFn = void* (*)(uint32_t);
			using GcFreeFn = void(*)(uint32_t);
			StringNewFn stringNew = nullptr;
			GcNewFn gcNew = nullptr;
			GcGetFn gcGet = nullptr;
			GcFreeFn gcFree = nullptr;

			// ---- camera / transform ----
			void* GetMain() { return camMain.fn ? ((void* (*)(void*))camMain.fn)(camMain.mi) : nullptr; }
			IL2CPP::Vector3 GetPos(void* transform) { return ((IL2CPP::Vector3(*)(void*, void*))trPos.fn)(transform, trPos.mi); }
			IL2CPP::Vector3 W2S(void* cam, IL2CPP::Vector3 p) { return ((IL2CPP::Vector3(*)(void*, IL2CPP::Vector3, void*))camW2S.fn)(cam, p, camW2S.mi); }
			int PixW(void* cam) { return camPixW.fn ? ((int(*)(void*, void*))camPixW.fn)(cam, camPixW.mi) : 0; }
			int PixH(void* cam) { return camPixH.fn ? ((int(*)(void*, void*))camPixH.fn)(cam, camPixH.mi) : 0; }
			bool IsMine(void* view) { return pvIsMine.fn ? ((bool(*)(void*, void*))pvIsMine.fn)(view, pvIsMine.mi) : false; }

			// ---- liveness: a destroyed Unity object must never be touched ----
			bool Alive(void* o)
			{
				if (!o) return false;
				return objAlive.fn ? ((bool(*)(void*, void*))objAlive.fn)(o, objAlive.mi) : true;
			}

			void* CompTransform(void* c) { return compGetTransform.fn ? ((void* (*)(void*, void*))compGetTransform.fn)(c, compGetTransform.mi) : nullptr; }
			Quat GetRot(void* t) { return ((Quat(*)(void*, void*))trGetRot.fn)(t, trGetRot.mi); }
			void SetRot(void* t, Quat q) { ((void(*)(void*, Quat, void*))trSetRot.fn)(t, q, trSetRot.mi); }

			Bounds GetBounds(void* collider) { return ((Bounds(*)(void*, void*))colBounds.fn)(collider, colBounds.mi); }

			// ---- GC handles keep managed objects alive while we hold raw pointers across frames ----
			uint32_t GcNew(void* o) { return (gcNew && o) ? gcNew(o, 0) : 0; }
			void* GcGet(uint32_t h) { return (gcGet && h) ? gcGet(h) : nullptr; }
			void GcFree(uint32_t h) { if (gcFree && h) gcFree(h); }

			// ---- chams ----
			void* NewString(const char* s) { return stringNew ? stringNew(s) : nullptr; }
			void* ShaderFind(const char* name)
			{
				void* s = NewString(name);
				return (s && shaderFind.fn) ? ((void* (*)(void*, void*))shaderFind.fn)(s, shaderFind.mi) : nullptr;
			}
			void* MatGetShader(void* m) { return ((void* (*)(void*, void*))matGetShader.fn)(m, matGetShader.mi); }
			void MatSetShader(void* m, void* s) { ((void(*)(void*, void*, void*))matSetShader.fn)(m, s, matSetShader.mi); }
			Color MatGetColor(void* m) { return ((Color(*)(void*, void*))matGetColor.fn)(m, matGetColor.mi); }
			void MatSetColor(void* m, Color c) { ((void(*)(void*, Color, void*))matSetColor.fn)(m, c, matSetColor.mi); }
			void MatSetInt(void* m, const char* name, int v)
			{
				void* s = NewString(name);
				if (s && matSetInt.fn) ((void(*)(void*, void*, int, void*))matSetInt.fn)(m, s, v, matSetInt.mi);
			}
			void MatSetQueue(void* m, int q) { if (matSetQueue.fn) ((void(*)(void*, int, void*))matSetQueue.fn)(m, q, matSetQueue.mi); }
			void* RendGetMaterials(void* r) { return ((void* (*)(void*, void*))rendGetMaterials.fn)(r, rendGetMaterials.mi); }
		};

		inline Api& Get()
		{
			static Api api;
			if (api.tried) return api;
			api.tried = true; // resolve once, so a failure doesn't repeat every frame

			void* camera = FindClass("UnityEngine.CoreModule", "UnityEngine", "Camera");
			void* transform = FindClass("UnityEngine.CoreModule", "UnityEngine", "Transform");
			void* photonView = FindClass("Assembly-CSharp", "", "PhotonView");
			void* collider = FindClass("UnityEngine.PhysicsModule", "UnityEngine", "Collider");
			void* renderer = FindClass("UnityEngine.CoreModule", "UnityEngine", "Renderer");
			void* material = FindClass("UnityEngine.CoreModule", "UnityEngine", "Material");
			void* shader = FindClass("UnityEngine.CoreModule", "UnityEngine", "Shader");
			void* uobject = FindClass("UnityEngine.CoreModule", "UnityEngine", "Object");
			void* component = FindClass("UnityEngine.CoreModule", "UnityEngine", "Component");

			api.camMain = FindMethod(camera, "get_main", 0);
			api.camW2S = FindMethod(camera, "WorldToScreenPoint", 1);   // the one-argument overload
			api.camPixW = FindMethod(camera, "get_pixelWidth", 0);
			api.camPixH = FindMethod(camera, "get_pixelHeight", 0);
			api.trPos = FindMethod(transform, "get_position", 0);
			api.pvIsMine = FindMethod(photonView, "get_isMine", 0);     // optional

			api.colBounds = FindMethod(collider, "get_bounds", 0);
			api.compGetTransform = FindMethod(component, "get_transform", 0);
			api.trGetRot = FindMethod(transform, "get_rotation", 0);
			api.trSetRot = FindMethod(transform, "set_rotation", 1);
			api.objAlive = FindMethod(uobject, "op_Implicit", 1);
			api.camScr1 = FindMethod(camera, "ScreenPointToRay", 1);
			api.camScr2 = FindMethod(camera, "ScreenPointToRay", 2);

			api.shaderFind = FindMethod(shader, "Find", 1);
			api.matGetShader = FindMethod(material, "get_shader", 0);
			api.matSetShader = FindMethod(material, "set_shader", 1);
			api.matGetColor = FindMethod(material, "get_color", 0);
			api.matSetColor = FindMethod(material, "set_color", 1);
			api.matSetInt = FindMethodStringArg(material, "SetInt", 2);
			api.matSetQueue = FindMethod(material, "set_renderQueue", 1); // optional
			api.rendGetMaterials = FindMethod(renderer, "get_materials", 0);

			api.stringNew = (Api::StringNewFn)GetExport("il2cpp_string_new");
			api.gcNew = (Api::GcNewFn)GetExport("il2cpp_gchandle_new");
			api.gcGet = (Api::GcGetFn)GetExport("il2cpp_gchandle_get_target");
			api.gcFree = (Api::GcFreeFn)GetExport("il2cpp_gchandle_free");

			api.ok = api.camMain.fn && api.camW2S.fn && api.trPos.fn;
			api.boundsOk = api.colBounds.fn != nullptr;
			api.chamsOk = api.shaderFind.fn && api.matGetShader.fn && api.matSetShader.fn && api.matGetColor.fn &&
				api.matSetColor.fn && api.matSetInt.fn && api.rendGetMaterials.fn && api.stringNew && api.gcNew && api.gcGet && api.gcFree;
			api.aimOk = api.camMain.fn && api.trPos.fn && api.compGetTransform.fn && api.trGetRot.fn && api.trSetRot.fn;
			api.teamOk = api.objAlive.fn && api.gcNew && api.gcGet && api.gcFree;
			return api;
		}
	}

	// ------------------------------------------------------------------------------------------------
	// Team check: the game keeps the teams in TeamController.firstTeamPlayers / secondTeamPlayers (List<Player_move_c>)
	// ------------------------------------------------------------------------------------------------
	namespace Team
	{
		inline void* g_local = nullptr;      // my own Player_move_c (only compared, never dereferenced)
		inline uint32_t g_tcHandle = 0;      // GC handle of the TeamController instance

		// The TeamController is captured when the game creates it (hook on its Awake), so nothing has to be searched for.
		inline void OnAwake(void* tc)
		{
			if (!tc) return;
			Unity::Api& api = Unity::Get();
			if (g_tcHandle) { api.GcFree(g_tcHandle); g_tcHandle = 0; }
			g_tcHandle = api.GcNew(tc);
			Logger::Info("TeamCheck: TeamController captured");
		}

		inline void OnDestroy(void* tc)
		{
			Unity::Api& api = Unity::Get();
			if (g_tcHandle && api.GcGet(g_tcHandle) == tc) { api.GcFree(g_tcHandle); g_tcHandle = 0; }
		}

		inline void* GetController(Unity::Api& api)
		{
			if (!g_tcHandle) return nullptr;
			void* tc = api.GcGet(g_tcHandle);
			if (tc && api.Alive(tc)) return tc;
			api.GcFree(g_tcHandle);
			g_tcHandle = 0;
			return nullptr;
		}

		inline bool ListContains(void* list, void* p)
		{
			if (!list) return false;
			void* items = *reinterpret_cast<void**>((char*)list + 0x10); // List<T>._items
			int size = *reinterpret_cast<int*>((char*)list + 0x18);       // List<T>._size
			if (!items || size <= 0 || size > 128) return false;
			for (int i = 0; i < size; i++)
				if (*reinterpret_cast<void**>((char*)items + 0x20 + 8 * i) == p) return true; // array data starts at +0x20
			return false;
		}

		inline int TeamOf(void* tc, void* player)
		{
			static uint32_t offFirst = GET_FIELDOFFSET("TeamController", "firstTeamPlayers");
			static uint32_t offSecond = GET_FIELDOFFSET("TeamController", "secondTeamPlayers");
			if (!tc || !player) return 0;
			if (offFirst && ListContains(*reinterpret_cast<void**>((char*)tc + offFirst), player)) return 1;
			if (offSecond && ListContains(*reinterpret_cast<void**>((char*)tc + offSecond), player)) return 2;
			return 0;
		}

		// Logger::Info takes a compile-time format string, so a runtime message is passed as an argument to "{}".
		inline void Say(const char* msg) { Logger::Info("{}", msg); }

		// true only when both players are positively found in the same team.
		// Logs why it can't tell (once per reason), so a non-working team check can be diagnosed from the log.
		inline bool IsMate(Unity::Api& api, void* player)
		{
			static bool saidUnavailable = false, saidNoLocal = false, saidNoController = false;
			static int sampleLogs = 0;

			if (!api.teamOk)
			{
				if (!saidUnavailable) { saidUnavailable = true; Say("TeamCheck: unavailable, the Unity functions it needs could not be resolved"); }
				return false;
			}
			if (!g_local)
			{
				if (!saidNoLocal) { saidNoLocal = true; Say("TeamCheck: my own player has not been identified yet"); }
				return false;
			}
			void* tc = GetController(api);
			if (!tc)
			{
				if (!saidNoController) { saidNoController = true; Say("TeamCheck: TeamController not captured yet (it is captured when a team match starts after the mod is loaded)"); }
				return false;
			}
			saidNoController = false; // report again if it disappears and later comes back

			int mine = TeamOf(tc, g_local);
			int theirs = TeamOf(tc, player);

			if (sampleLogs < 8)
			{
				sampleLogs++;
				char buf[96];
				snprintf(buf, sizeof(buf), "TeamCheck: my team = %d, this player's team = %d (0 = not found in either list)", mine, theirs);
				Say(buf);
			}
			return mine != 0 && theirs != 0 && mine == theirs;
		}
	}

	// ------------------------------------------------------------------------------------------------
	// Chams: swap the player's materials to Hidden/Internal-Colored with ZTest = Always (draws through walls).
	// Originals are remembered so toggling off restores the exact look.
	// ------------------------------------------------------------------------------------------------
	namespace Chams
	{
		struct Rec { uint32_t matHandle; uint32_t shaderHandle; Unity::Color color; };

		inline std::unordered_map<void*, Rec> g_recs;       // main thread only
		inline std::unordered_map<void*, ULONGLONG> g_lastScan;
		inline void* g_shader = nullptr;
		inline uint32_t g_shaderHandle = 0;
		inline bool g_shaderTried = false;
		inline ULONGLONG g_lastPrune = 0;

		inline bool EnsureShader(Unity::Api& api)
		{
			if (g_shader) return true;
			if (g_shaderTried) return false;
			g_shaderTried = true;

			g_shader = api.ShaderFind("Hidden/Internal-Colored");
			if (g_shader)
			{
				g_shaderHandle = api.GcNew(g_shader);
				Logger::Info("Chams: shader found");
				return true;
			}
			Logger::Info("Chams: shader Hidden/Internal-Colored not found in this build, chams unavailable");
			return false;
		}

		inline void Restore(Unity::Api& api, void* mat, const Rec& r)
		{
			if (api.Alive(mat))
			{
				void* orig = api.GcGet(r.shaderHandle);
				if (orig) api.MatSetShader(mat, orig);
				api.MatSetColor(mat, r.color);
			}
			api.GcFree(r.matHandle);
			api.GcFree(r.shaderHandle);
		}

		inline void RevertAll(Unity::Api& api)
		{
			if (g_recs.empty()) return;
			for (auto& kv : g_recs) Restore(api, kv.first, kv.second);
			g_recs.clear();
			g_lastScan.clear();
		}

		inline void PruneDead(Unity::Api& api)
		{
			ULONGLONG now = GetTickCount64();
			if (now - g_lastPrune < 3000) return;
			g_lastPrune = now;
			for (auto it = g_lastScan.begin(); it != g_lastScan.end();)
				it = (now - it->second > 10000) ? g_lastScan.erase(it) : std::next(it);
			for (auto it = g_recs.begin(); it != g_recs.end();)
			{
				if (!api.Alive(it->first))
				{
					api.GcFree(it->second.matHandle);
					api.GcFree(it->second.shaderHandle);
					it = g_recs.erase(it);
				}
				else ++it;
			}
		}

		// want = true: apply chams to this player. want = false: restore any of this player's materials we changed.
		inline void Process(Unity::Api& api, IL2CPP::Object* player, bool want)
		{
			if (!api.chamsOk) return;
			if (want && !EnsureShader(api)) return;

			ULONGLONG now = GetTickCount64();
			ULONGLONG& last = g_lastScan[player];
			if (now - last < 1000) return; // rescan each player once per second
			last = now;

			static uint32_t offs[4] = {
				(uint32_t)GET_FIELDOFFSET("Player_move_c", "playerBodyRenderer"),
				(uint32_t)GET_FIELDOFFSET("Player_move_c", "playerHeadRenderer"),
				(uint32_t)GET_FIELDOFFSET("Player_move_c", "playerArmsRenderer"),
				(uint32_t)GET_FIELDOFFSET("Player_move_c", "playerLegsRenderer")
			};

			for (int k = 0; k < 4; k++)
			{
				if (!offs[k]) continue;
				void* rend = *reinterpret_cast<void**>((char*)player + offs[k]);
				if (!rend || !api.Alive(rend)) continue;

				void* arr = api.RendGetMaterials(rend);
				if (!arr) continue;
				uint64_t count = *reinterpret_cast<uint64_t*>((char*)arr + 0x18); // il2cpp array length
				if (count == 0 || count > 16) continue;

				for (uint64_t i = 0; i < count; i++)
				{
					void* mat = *reinterpret_cast<void**>((char*)arr + 0x20 + 8 * i);
					if (!mat || !api.Alive(mat)) continue;

					auto it = g_recs.find(mat);
					if (want)
					{
						if (it != g_recs.end()) continue; // already done
						void* orig = api.MatGetShader(mat);
						if (!orig || orig == g_shader) continue;

						Rec r;
						r.color = api.MatGetColor(mat);
						r.matHandle = api.GcNew(mat);
						r.shaderHandle = api.GcNew(orig);

						api.MatSetShader(mat, g_shader);
						api.MatSetColor(mat, Unity::Color{ 1.0f, 0.24f, 0.24f, 1.0f });
						api.MatSetInt(mat, "_ZTest", 8);   // 8 = Always
						api.MatSetQueue(mat, 4000);        // draw late so walls don't paint over it
						g_recs[mat] = r;
					}
					else if (it != g_recs.end())
					{
						Restore(api, mat, it->second);
						g_recs.erase(it);
					}
				}
			}
		}
	}

	// ------------------------------------------------------------------------------------------------

	// Call from the Player_move_c.Update hook (main thread). Safe to call for every player each frame.
	inline void CollectImpl(IL2CPP::Object* player)
	{
		if (!player) return;

		static std::unordered_set<void*> seen;
		if (seen.insert(player).second)
		{
			char buf[64];
			snprintf(buf, sizeof(buf), "Esp: tracking player #%zu", seen.size());
			Logger::Info("{}", buf);
		}

		Unity::Api& api = Unity::Get();
		if (!api.ok) return;

		const bool wantEsp = Variables::Visuals::m_bESP || Variables::Visuals::m_bLines;
		const bool wantChams = Variables::Visuals::m_bChams;
		const bool wantAim = Variables::Aim::m_bAimbot || Variables::Aim::m_bSilentAim;

		if (!wantChams) Chams::RevertAll(api); // chams switched off: put every material back
		if (!wantEsp && !wantChams && !wantAim) return;

		static uint32_t offBody = (uint32_t)GET_FIELDOFFSET("Player_move_c", "myPlayerTransform");   // 0x488
		static uint32_t offHead = (uint32_t)GET_FIELDOFFSET("Player_move_c", "PlayerHeadTransform"); // 0x540
		static uint32_t offView = (uint32_t)GET_FIELDOFFSET("Player_move_c", "photonView");          // 0x4D0
		static uint32_t offBodyCol = (uint32_t)GET_FIELDOFFSET("Player_move_c", "bodyCollayder");    // CapsuleCollider (sic)
		static uint32_t offHeadCol = (uint32_t)GET_FIELDOFFSET("Player_move_c", "headCollider");     // BoxCollider
		static uint32_t offSkin = (uint32_t)GET_FIELDOFFSET("Player_move_c", "mySkinName");         // SkinName
		static uint32_t offSkinMine = (uint32_t)GET_FIELDOFFSET("SkinName", "isMine");               // bool
		if (!offBody) return;

		auto field = [&](uint32_t off) -> void*
			{
				return off ? *reinterpret_cast<void**>((uint64_t)player + off) : nullptr;
			};

		// Every Unity object is checked for liveness before it is used: while a match ends, players keep
		// updating for a moment with their transforms and colliders already destroyed.
		void* body = field(offBody);
		if (!body || !api.Alive(body)) return;

		// Am I this player? A plain field read first (SkinName.isMine), then photonView.isMine.
		bool isMe = false;
		{
			void* skin = field(offSkin);
			if (skin && offSkinMine && api.Alive(skin))
				isMe = *reinterpret_cast<bool*>((char*)skin + offSkinMine);
			if (!isMe)
			{
				void* view = field(offView);
				if (view && api.Alive(view) && api.IsMine(view)) isMe = true;
			}
		}
		if (isMe)
		{
			Team::g_local = player; // remember which one is me, for the team checks
			return;
		}

		// Team: only looked up when one of the team checks is on. The ESP and the aim have separate toggles.
		const bool mate = (Variables::Visuals::m_bTeamCheck || Variables::Aim::m_bTeamCheck) && Team::IsMate(api, player);
		const bool hideVisuals = Variables::Visuals::m_bTeamCheck && mate;

		if (wantChams)
		{
			if (hideVisuals)
			{
				if (!Chams::g_recs.empty()) Chams::Process(api, player, false);
			}
			else
			{
				Chams::PruneDead(api);
				Chams::Process(api, player, true);
			}
		}
		if (!wantEsp && !wantAim) return;

		void* cam = api.GetMain();
		if (!cam || !api.Alive(cam)) return;

		void* headT = field(offHead);
		if (headT && !api.Alive(headT)) headT = nullptr;

		// ---- world-space box ----
		IL2CPP::Vector3 mn{ 0, 0, 0 }, mx{ 0, 0, 0 };
		bool haveBox = false;

		if (api.boundsOk)
		{
			auto addBounds = [&](uint32_t off)
				{
					void* col = field(off);
					if (!col || !api.Alive(col)) return;
					Unity::Bounds b = api.GetBounds(col);
					if (b.extents.x + b.extents.y + b.extents.z < 0.05f) return; // disabled collider gives an empty box
					IL2CPP::Vector3 lo{ b.center.x - b.extents.x, b.center.y - b.extents.y, b.center.z - b.extents.z };
					IL2CPP::Vector3 hi{ b.center.x + b.extents.x, b.center.y + b.extents.y, b.center.z + b.extents.z };
					if (!haveBox) { mn = lo; mx = hi; haveBox = true; return; }
					if (lo.x < mn.x) mn.x = lo.x; if (lo.y < mn.y) mn.y = lo.y; if (lo.z < mn.z) mn.z = lo.z;
					if (hi.x > mx.x) mx.x = hi.x; if (hi.y > mx.y) mx.y = hi.y; if (hi.z > mx.z) mx.z = hi.z;
				};
			addBounds(offBodyCol);
			addBounds(offHeadCol);
		}

		if (!haveBox)
		{
			// Fallback: from the transforms, and never shorter than a normal player.
			IL2CPP::Vector3 foot = api.GetPos(body);
			float topY = (headT ? api.GetPos(headT).y : foot.y + 1.8f) + 0.25f;
			float botY = foot.y < topY - 1.9f ? foot.y : topY - 1.9f;
			mn = IL2CPP::Vector3{ foot.x - 0.45f, botY, foot.z - 0.45f };
			mx = IL2CPP::Vector3{ foot.x + 0.45f, topY, foot.z + 0.45f };
		}

		// ---- project the 8 corners, take the screen rect ----
		float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
		for (int i = 0; i < 8; i++)
		{
			IL2CPP::Vector3 p{ (i & 1) ? mx.x : mn.x, (i & 2) ? mx.y : mn.y, (i & 4) ? mx.z : mn.z };
			IL2CPP::Vector3 s = api.W2S(cam, p);
			if (s.z <= 0.0f) // part of the box is behind the camera
			{
				std::lock_guard<std::mutex> lock(g_lock);
				g_entries.erase(player);
				return;
			}
			if (s.x < minX) minX = s.x; if (s.x > maxX) maxX = s.x;
			if (s.y < minY) minY = s.y; if (s.y > maxY) maxY = s.y;
		}

		IL2CPP::Vector3 centre{ (mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f };
		IL2CPP::Vector3 sCentre = api.W2S(cam, centre);
		if (sCentre.z < 1.5f) return; // almost certainly my own body when photonView is unavailable

		Entry e;
		e.minX = minX; e.minY = minY; e.maxX = maxX; e.maxY = maxY;
		e.depth = sCentre.z;
		e.camW = (float)api.PixW(cam);
		e.camH = (float)api.PixH(cam);
		e.time = GetTickCount64();
		e.mate = mate;
		e.hasAim = false; e.aimX = 0.0f; e.aimY = 0.0f; e.aimWorld = IL2CPP::Vector3{ 0, 0, 0 };
		if (e.camW <= 0.0f || e.camH <= 0.0f) return;

		// ---- aim point: the head ----
		if (wantAim)
		{
			IL2CPP::Vector3 aimW = headT ? api.GetPos(headT) : IL2CPP::Vector3{ centre.x, mx.y - 0.3f, centre.z };
			IL2CPP::Vector3 sA = api.W2S(cam, aimW);
			if (sA.z > 0.0f)
			{
				e.hasAim = true;
				e.aimX = sA.x; e.aimY = sA.y;
				e.aimWorld = aimW;
			}
		}

		std::lock_guard<std::mutex> lock(g_lock);
		g_entries[player] = e;
	}

	// Managed exceptions raised by a Unity call on a destroyed object are caught here instead of killing the game.
	inline void Collect(IL2CPP::Object* player)
	{
		try
		{
			CollectImpl(player);
		}
		catch (...)
		{
			static bool logged = false;
			if (!logged) { logged = true; Logger::Info("Esp: a Unity call threw and was ignored (object destroyed?)"); }
		}
	}

	// Call from the ImGui render hook every frame. Reads only the stored numbers.
	inline void Draw()
	{
		ImVec2 disp = ImGui::GetIO().DisplaySize;
		g_dispW = disp.x; // the aim code needs this to turn the FOV radius into camera pixels
		g_dispH = disp.y;
		g_menuOpen = ImGui::GetIO().MouseDrawCursor;

		if (!Variables::Visuals::m_bESP && !Variables::Visuals::m_bLines) return;

		std::vector<Entry> list;
		{
			std::lock_guard<std::mutex> lock(g_lock);
			ULONGLONG now = GetTickCount64();
			for (auto it = g_entries.begin(); it != g_entries.end();)
			{
				if (now - it->second.time > 300) it = g_entries.erase(it); // stale: destroyed, off screen or hidden
				else { list.push_back(it->second); ++it; }
			}
		}
		if (list.empty()) return;

		ImDrawList* dl = ImGui::GetBackgroundDrawList();

		for (const Entry& e : list)
		{
			if (Variables::Visuals::m_bTeamCheck && e.mate) continue; // team check: teammates are not drawn

			float sx = disp.x / e.camW, sy = disp.y / e.camH;
			float l = e.minX * sx, r = e.maxX * sx;
			float t = disp.y - e.maxY * sy; // flip: Unity y goes up, ImGui y goes down
			float b = disp.y - e.minY * sy;

			if (b - t < 4.0f) continue;
			float cx = (l + r) * 0.5f;

			if (Variables::Visuals::m_bESP)
			{
				ImVec2 bmin(l, t), bmax(r, b);
				dl->AddRect(bmin, bmax, IM_COL32(0, 0, 0, 255), 0.0f, 0, 3.0f);
				dl->AddRect(bmin, bmax, IM_COL32(255, 60, 60, 255), 0.0f, 0, 1.5f);

				char buf[16];
				snprintf(buf, sizeof(buf), "%dm", (int)e.depth);
				dl->AddText(ImVec2(cx - 12.0f, t - 14.0f), IM_COL32(255, 255, 255, 255), buf);
			}
			if (Variables::Visuals::m_bLines)
				dl->AddLine(ImVec2(disp.x * 0.5f, disp.y), ImVec2(cx, b), IM_COL32(255, 60, 60, 200), 1.0f);
		}
	}
}