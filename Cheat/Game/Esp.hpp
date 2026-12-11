// Esp.hpp
#pragma once
// ESP + chams + team check + names + skeleton + visible check + health.
// Everything that touches Unity objects runs on the game's main thread (from the Player_move_c.Update hook via Esp::Collect).
// The ImGui render hook only reads plain numbers (Esp::Draw).

#include <Windows.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <array>
#include <mutex>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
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
		bool visible;                 // true unless the aim visible check positively says otherwise
		bool hasName;
		std::string name;
		std::vector<std::array<float, 4>> skelLines; // x1,y1,x2,y2 per segment, same Unity camera-pixel space as minX/minY
		bool hasHealth;                // true once HealthGate trusts the reads, see Api::getCurHealth
		float health;                  // 0..maxHealth, or 0 if hasHealth is false
		float maxHealth;               // from PlayerDamageable.get_maxHealth(); confirmed method name for this build
	};

	inline std::unordered_map<void*, Entry> g_entries;
	inline std::mutex g_lock;
	inline std::atomic<float> g_dispW{ 0.0f }, g_dispH{ 0.0f }; // ImGui display size, written by Draw, read by the aim code
	inline std::atomic<bool> g_menuOpen{ false };               // written by Draw, read by the aim code
	inline std::atomic<int> g_isMeLogBudget{ 8 };               // isMe diagnostic hits left to log; reset on each match start

	// User-editable colors, RGBA 0..1. Written by the menu (render thread); box/line/skeleton read on the render
	// thread, chams read on the main thread. Aligned 4-byte float stores are not torn on x64, worst case is one
	// frame with a half-updated color.
	namespace Colors
	{
		inline float m_fBox[4] = { 1.0f, 0.235f, 0.235f, 1.0f };
		inline float m_fLine[4] = { 1.0f, 0.235f, 0.235f, 0.784f };
		inline float m_fChams[4] = { 1.0f, 0.24f, 0.24f, 1.0f }; // alpha unused: Internal-Colored is drawn opaque here
		inline float m_fFov[4] = { 1.0f, 1.0f, 1.0f, 0.9f };     // FOV circle; menu overwrites with the theme color on the first frame
		inline float m_fSkeleton[4] = { 0.1f, 1.0f, 0.3f, 1.0f };
		inline float m_fHealth[4] = { 0.25f, 0.95f, 0.3f, 1.0f };     // fill, shown full-bright
		inline float m_fHealthBg[4] = { 0.08f, 0.08f, 0.08f, 0.85f }; // empty portion of the bar
	}

	// FIX: every call site that used `static uint32_t offX = GET_FIELDOFFSET(...)` latched on whatever
	// GET_FIELDOFFSET returned on the *first* call, including 0 if the owning type's field metadata wasn't
	// registered yet at that exact moment. This cache only remembers a *nonzero* result; a 0 falls through
	// uncached so the next caller (next frame, next player) tries GET_FIELDOFFSET again.
	inline uint32_t ResolveOffset(const char* cls, const char* field)
	{
		static std::unordered_map<std::string, uint32_t> cache;
		std::string key = cls;
		key += "::";
		key += field;

		auto it = cache.find(key);
		if (it != cache.end()) return it->second;

		uint32_t off = (uint32_t)GET_FIELDOFFSET(cls, field);
		if (off != 0) cache.emplace(key, off);
		return off;
	}

	// Strips <...> tags from a TextMesh string (nicknames are sometimes rich-text colored). Verify live whether
	// this build's nick labels actually use rich text; if not, this is a harmless no-op.
	inline std::string StripTags(const std::string& s)
	{
		std::string out;
		out.reserve(s.size());
		bool inTag = false;
		for (char c : s)
		{
			if (c == '<') inTag = true;
			else if (c == '>') inTag = false;
			else if (!inTag) out.push_back(c);
		}
		return out;
	}

	// Counts where CollectImpl stops, printed every 3 seconds. Main thread only.
	namespace Diag
	{
		enum Exit { NoApi, NoOffset, NoBody, Me, NoCamera, Behind, TooClose, NoScreen, Stored, Count };
		inline unsigned g_n[Count] = {};

		inline void Hit(Exit e)
		{
			g_n[e]++;
			static ULONGLONG last = 0;
			const ULONGLONG now = GetTickCount64();
			if (now - last < 3000) return;
			last = now;

			char buf[256];
			snprintf(buf, sizeof(buf), "Esp: noApi %u, noOffset %u, noBody %u, me %u, noCam %u, behind %u, tooClose %u, noScreen %u, stored %u",
				g_n[NoApi], g_n[NoOffset], g_n[NoBody], g_n[Me], g_n[NoCamera], g_n[Behind], g_n[TooClose], g_n[NoScreen], g_n[Stored]);
			Logger::Info("{}", buf);
			for (unsigned& n : g_n) n = 0;
		}
	}

	// ------------------------------------------------------------------------------------------------
	// Plausibility gate for Api::getCurHealth (see the comment above its resolution in Unity::Get()).
	// That getter is reached through a fixed RVA, not a by-name lookup, so it has never been confirmed
	// against this build at runtime. This does not confirm it either -- it only rules out the obvious
	// failure (NaN, huge, negative), by refusing to show health bars until a run of reads has all landed
	// inside 0..50 (the game's known HP ceiling, confirmed from a different cheat's own clamp on the same
	// field). Once trusted, compare at least one bar against that player's real HUD HP once, live.
	// ------------------------------------------------------------------------------------------------
	namespace HealthGate
	{
		inline std::atomic<bool> g_trusted{ false };
		inline std::atomic<int> g_goodStreak{ 0 };
		inline std::atomic<int> g_badLogged{ 0 };
		inline std::atomic<int> g_sampleLogged{ 0 };
		constexpr int kStreakToTrust = 90; // plausible reads in a row, across however many players call in

		inline bool Accept(float v)
		{
			if (g_trusted.load()) return true;

			const bool plausible = std::isfinite(v) && v >= 0.0f && v <= 50.0f;
			if (plausible)
			{
				const int s = g_goodStreak.fetch_add(1) + 1;
				g_badLogged = 0;
				if (s >= kStreakToTrust && !g_trusted.exchange(true))
				{
					Logger::Info("{}", "HealthGate: curHealth RVA stayed inside 0..50 for a sustained run, trusting it. "
						"This is not live confirmation -- check at least one bar against that player's real HUD HP once.");
				}
				return g_trusted.load();
			}

			g_goodStreak = 0;
			if (g_badLogged.fetch_add(1) + 1 <= 5)
			{
				char buf[96];
				snprintf(buf, sizeof(buf), "HealthGate: curHealth RVA returned %.2f, outside 0..50 -- offset is likely wrong for this build", v);
				Logger::Info("{}", buf);
			}
			return false;
		}

		// Called once health is trusted, so rin has a few real numbers to eyeball against the HUD.
		inline void LogSample(float v)
		{
			if (g_sampleLogged.fetch_add(1) >= 10) return;
			char buf[96];
			snprintf(buf, sizeof(buf), "HealthGate: sample curHealth read -> %.2f", v);
			Logger::Info("{}", buf);
		}
	}

	namespace Unity
	{
		// Everything is resolved by name through the il2cpp exports, so nothing depends on indices or fixed offsets --
		// except Api::getCurHealth below, which is the one deliberate exception, and is gated accordingly.
		struct Method { void* fn = nullptr; void* mi = nullptr; };
		struct Bounds { IL2CPP::Vector3 center; IL2CPP::Vector3 extents; };
		struct Color { float r, g, b, a; };
		struct Quat { float x, y, z, w; };
		using Il2CppGCHandle = void*; // pointer-sized on Unity 6

		inline void* GetModuleBase()
		{
			return (void*)GetModuleHandleA("GameAssembly.dll");
		}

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

		// Tries each assembly in order until one has the class. Used where this dump doesn't confirm which
		// module a UnityEngine class ships in (TextMesh, SkinnedMeshRenderer).
		inline void* FindClassAny(const char* ns, const char* name, const char* const* assemblies, size_t count)
		{
			for (size_t i = 0; i < count; i++)
			{
				void* k = FindClass(assemblies[i], ns, name);
				if (k) return k;
			}
			return nullptr;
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

		// Offset of the first field declared on klass whose type name equals typeName. For obfuscated field
		// names: the type name (e.g. "PlayerDamageable") survives the obfuscation, the field name does not.
		inline uint32_t FindFieldOffsetByType(void* klass, const char* typeName)
		{
			using GetFieldsFn = void* (*)(void*, void**);
			using FieldTypeFn = void* (*)(void*);
			using FieldOffsetFn = size_t(*)(void*);
			using TypeNameFn = char* (*)(void*);
			using FreeFn = void(*)(void*);

			static auto getFields = (GetFieldsFn)GetExport("il2cpp_class_get_fields");
			static auto fieldType = (FieldTypeFn)GetExport("il2cpp_field_get_type");
			static auto fieldOffset = (FieldOffsetFn)GetExport("il2cpp_field_get_offset");
			static auto typeName_ = (TypeNameFn)GetExport("il2cpp_type_get_name");
			static auto il2cppFree = (FreeFn)GetExport("il2cpp_free");

			if (!klass || !getFields || !fieldType || !fieldOffset || !typeName_) return 0;

			void* iter = nullptr;
			while (void* f = getFields(klass, &iter))
			{
				void* t = fieldType(f);
				if (!t) continue;
				char* n = typeName_(t);
				if (!n) continue;
				const bool match = std::strcmp(n, typeName) == 0;
				if (il2cppFree) il2cppFree(n);
				if (match)
				{
					const size_t off = fieldOffset(f);
					return (off > 0 && off < 0x10000) ? (uint32_t)off : 0;
				}
			}
			return 0;
		}

		struct Api
		{
			bool ok = false;        // camera + transform: enough for ESP
			bool boundsOk = false;  // collider bounds (accurate boxes)
			bool chamsOk = false;   // everything chams needs
			bool teamOk = false;    // everything the team check needs
			bool aimOk = false;     // everything aimbot / silent aim need
			bool namesOk = false;   // nickname reading
			bool skeletonOk = false;
			bool visibleOk = false; // aim visible check (see the Linecast overload warning in chat)
			bool healthOk = false;  // maxHealth only; resolved by name, confirmed method
			bool healthCurResolved = false; // current health pointer is non-null; NOT the same as verified, see HealthGate

			Method camMain, camW2S, camPixW, camPixH, trPos, pvIsMine;
			Method colBounds;
			Method compGetTransform, trGetRot, trSetRot;
			Method objAlive;
			Method camScr1, camScr2;   // Camera.ScreenPointToRay(Vector3) and (Vector3, eye): the shot ray for silent aim
			Method shaderFind, matGetShader, matSetShader, matGetColor, matSetColor, matSetInt, matSetQueue, rendGetMaterials;

			// Team check: PlayerDamageable.IsEnemyTo(Player_move_c), the game's own test.
			Method dmgIsEnemy;
			uint32_t offDamageable = 0; // Player_move_c -> PlayerDamageable (dump: 0x778, obfuscated name)
			uint32_t offDmgOwner = 0;   // PlayerDamageable -> its Player_move_c (dump: 0x20), used to validate
			Method dmgMaxHealth;        // PlayerDamageable.get_maxHealth(); confirmed name in the dump

			// Current health: curHealth's accessor names are obfuscated on Player_move_c in this build (no
			// "curHealth"-like string survives in its method list), so FindMethod() -- the by-name lookup every
			// other member here uses -- cannot find it. These two are instead a fixed RVA off GameAssembly.dll's
			// base, derived by walking forward from get_SumDamagesIndicatorPlaceHolder (a nearby method whose
			// name DID survive): 6 methods on for the getter, 7 for the setter. That walk mirrors how a
			// different, unrelated cheat for this same game resolves the identical pair on its own build, and
			// the method *shapes* at that position in THIS dump (float(), void(float)) match what a health
			// accessor should look like. None of that is the same as a live-confirmed offset, which is why
			// healthCurResolved only means "the pointer is non-null", and every read still goes through
			// HealthGate::Accept before anything trusts it.
			// [RVA 0x1FFA910 getter / 0x1FF7C20 setter | build: dump.cs uploaded 2026-12-11 | derived, NOT live-verified]
			using GetHealthFn = float(*)(void*);
			GetHealthFn getCurHealth = nullptr;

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

			// ---- team ----
			bool IsEnemyTo(void* damageable, void* otherPlayer)
			{
				return ((bool(*)(void*, void*, void*))dmgIsEnemy.fn)(damageable, otherPlayer, dmgIsEnemy.mi);
			}
			float MaxHealth(void* damageable)
			{
				return dmgMaxHealth.fn ? ((float(*)(void*, void*))dmgMaxHealth.fn)(damageable, dmgMaxHealth.mi) : 0.0f;
			}

			// ---- current health: raw RVA call, no MethodInfo* (get_curHealth/set_curHealth on the real cheat
			// this was cross-checked against take only the instance pointer, no trailing method-info arg, since
			// neither is generic). Returns -1.0f when the pointer never resolved, which fails HealthGate::Accept
			// on its own (outside 0..50) so nothing extra is needed to gate an unresolved pointer.
			float CurHealth(void* player)
			{
				return (getCurHealth && player) ? getCurHealth(player) : -1.0f;
			}

			// ---- names ----
			void* GetText(void* tm) { return tmGetText.fn ? ((void* (*)(void*, void*))tmGetText.fn)(tm, tmGetText.mi) : nullptr; }
			std::string GetString(void* str)
			{
				if (!str || !stringChars || !stringLength) return std::string();
				int32_t len = stringLength(str);
				if (len <= 0 || len > 256) return std::string();
				const uint16_t* chars = stringChars(str);
				if (!chars) return std::string();
				std::string out;
				out.reserve(len);
				for (int32_t i = 0; i < len; i++)
				{
					uint16_t c = chars[i];
					out.push_back(c < 128 ? (char)c : '?'); // non-ASCII names come through as '?'; verify live if nicknames use them
				}
				return out;
			}

			// ---- skeleton ----
			void* GetBones(void* renderer) { return boneGet.fn ? ((void* (*)(void*, void*))boneGet.fn)(renderer, boneGet.mi) : nullptr; }
			void* GetParent(void* t) { return trGetParent.fn ? ((void* (*)(void*, void*))trGetParent.fn)(t, trGetParent.mi) : nullptr; }

			// ---- visible check ----
			int32_t GetLayer(void* comp)
			{
				if (!comp || !compGetGameObject.fn || !goGetLayer.fn) return -1;
				void* go = ((void* (*)(void*, void*))compGetGameObject.fn)(comp, compGetGameObject.mi);
				if (!go) return -1;
				return ((int32_t(*)(void*, void*))goGetLayer.fn)(go, goGetLayer.mi);
			}
			bool Linecast(IL2CPP::Vector3 start, IL2CPP::Vector3 end, int32_t mask, int32_t triggerInteraction)
			{
				return physLinecast.fn
					? ((bool(*)(IL2CPP::Vector3, IL2CPP::Vector3, int32_t, int32_t, void*))physLinecast.fn)(start, end, mask, triggerInteraction, physLinecast.mi)
					: false;
			}

			// ---- GC handles keep managed objects alive while we hold raw pointers across frames ----
			Il2CppGCHandle GcNew(void* o) { return (gcNew && o) ? gcNew(o, false) : nullptr; }
			void* GcGet(Il2CppGCHandle h) { return (gcGet && h) ? gcGet(h) : nullptr; }
			void GcFree(Il2CppGCHandle h) { if (gcFree && h) gcFree(h); }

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

			// Names
			Method tmGetText;
			using StringCharsFn = const uint16_t* (*)(void*);
			using StringLengthFn = int32_t(*)(void*);
			StringCharsFn stringChars = nullptr;
			StringLengthFn stringLength = nullptr;

			// Skeleton
			Method boneGet;      // SkinnedMeshRenderer.get_bones()
			Method trGetParent;  // Transform.get_parent()

			// Visible check
			Method physLinecast;        // Physics.Linecast(Vector3, Vector3, int, QueryTriggerInteraction) -- see overload warning
			Method compGetGameObject;   // Component.get_gameObject()
			Method goGetLayer;          // GameObject.get_layer()

			using StringNewFn = void* (*)(const char*);
			using GcNewFn = Il2CppGCHandle(*)(void*, bool);
			using GcGetFn = void* (*)(Il2CppGCHandle);
			using GcFreeFn = void(*)(Il2CppGCHandle);
			StringNewFn stringNew = nullptr;
			GcNewFn gcNew = nullptr;
			GcGetFn gcGet = nullptr;
			GcFreeFn gcFree = nullptr;
		};

		inline Api& Get()
		{
			static Api api;
			static ULONGLONG lastTry = 0;

			const bool complete = api.ok && api.boundsOk && api.chamsOk && api.aimOk && api.teamOk &&
				api.namesOk && api.skeletonOk && api.visibleOk && api.healthOk && api.healthCurResolved;
			if (complete) return api;

			const ULONGLONG now = GetTickCount64();
			if (now - lastTry < 1000) return api;
			lastTry = now;

			void* camera = FindClass("UnityEngine.CoreModule", "UnityEngine", "Camera");
			void* transform = FindClass("UnityEngine.CoreModule", "UnityEngine", "Transform");
			void* photonView = FindClass("Assembly-CSharp", "", "PhotonView");
			void* collider = FindClass("UnityEngine.PhysicsModule", "UnityEngine", "Collider");
			void* renderer = FindClass("UnityEngine.CoreModule", "UnityEngine", "Renderer");
			void* material = FindClass("UnityEngine.CoreModule", "UnityEngine", "Material");
			void* shader = FindClass("UnityEngine.CoreModule", "UnityEngine", "Shader");
			void* uobject = FindClass("UnityEngine.CoreModule", "UnityEngine", "Object");
			void* component = FindClass("UnityEngine.CoreModule", "UnityEngine", "Component");
			void* playerMove = FindClass("Assembly-CSharp", "", "Player_move_c");
			void* playerDmg = FindClass("Assembly-CSharp", "", "PlayerDamageable");
			void* physicsClass = FindClass("UnityEngine.PhysicsModule", "UnityEngine", "Physics");
			void* gameObjectClass = FindClass("UnityEngine.CoreModule", "UnityEngine", "GameObject");

			static const char* kSkinnedMeshAsm[] = { "UnityEngine.AnimationModule", "UnityEngine.CoreModule", "UnityEngine" };
			void* skinnedMeshRenderer = FindClassAny("UnityEngine", "SkinnedMeshRenderer", kSkinnedMeshAsm, 3);

			static const char* kTextMeshAsm[] = { "UnityEngine.TextRenderingModule", "UnityEngine.CoreModule", "UnityEngine" };
			void* textMesh = FindClassAny("UnityEngine", "TextMesh", kTextMeshAsm, 3);

			if (!api.camMain.fn)   api.camMain = FindMethod(camera, "get_main", 0);
			if (!api.camW2S.fn)    api.camW2S = FindMethod(camera, "WorldToScreenPoint", 1);   // the one-argument overload
			if (!api.camPixW.fn)   api.camPixW = FindMethod(camera, "get_pixelWidth", 0);
			if (!api.camPixH.fn)   api.camPixH = FindMethod(camera, "get_pixelHeight", 0);
			if (!api.trPos.fn)     api.trPos = FindMethod(transform, "get_position", 0);
			if (!api.pvIsMine.fn)  api.pvIsMine = FindMethod(photonView, "get_isMine", 0);     // optional

			if (!api.colBounds.fn)        api.colBounds = FindMethod(collider, "get_bounds", 0);
			if (!api.compGetTransform.fn) api.compGetTransform = FindMethod(component, "get_transform", 0);
			if (!api.trGetRot.fn)         api.trGetRot = FindMethod(transform, "get_rotation", 0);
			if (!api.trSetRot.fn)         api.trSetRot = FindMethod(transform, "set_rotation", 1);
			if (!api.objAlive.fn)         api.objAlive = FindMethod(uobject, "op_Implicit", 1);
			if (!api.camScr1.fn)          api.camScr1 = FindMethod(camera, "ScreenPointToRay", 1);
			if (!api.camScr2.fn)          api.camScr2 = FindMethod(camera, "ScreenPointToRay", 2);

			if (!api.shaderFind.fn)       api.shaderFind = FindMethod(shader, "Find", 1);
			if (!api.matGetShader.fn)     api.matGetShader = FindMethod(material, "get_shader", 0);
			if (!api.matSetShader.fn)     api.matSetShader = FindMethod(material, "set_shader", 1);
			if (!api.matGetColor.fn)      api.matGetColor = FindMethod(material, "get_color", 0);
			if (!api.matSetColor.fn)      api.matSetColor = FindMethod(material, "set_color", 1);
			if (!api.matSetInt.fn)        api.matSetInt = FindMethodStringArg(material, "SetInt", 2);
			if (!api.matSetQueue.fn)      api.matSetQueue = FindMethod(material, "set_renderQueue", 1); // optional
			if (!api.rendGetMaterials.fn) api.rendGetMaterials = FindMethod(renderer, "get_materials", 0);

			if (!api.dmgIsEnemy.fn)    api.dmgIsEnemy = FindMethod(playerDmg, "IsEnemyTo", 1);
			if (!api.offDamageable)    api.offDamageable = FindFieldOffsetByType(playerMove, "PlayerDamageable");
			if (!api.offDmgOwner)      api.offDmgOwner = FindFieldOffsetByType(playerDmg, "Player_move_c"); // optional
			if (!api.dmgMaxHealth.fn)  api.dmgMaxHealth = FindMethod(playerDmg, "get_maxHealth", 0);

			// See the long comment on Api::getCurHealth above for why this is an RVA and not a FindMethod() call.
			if (!api.getCurHealth)
			{
				void* base = GetModuleBase();
				if (base)
					api.getCurHealth = reinterpret_cast<Api::GetHealthFn>((char*)base + 0x1FFA910);
			}
			api.healthCurResolved = api.getCurHealth != nullptr;

			if (!api.tmGetText.fn)     api.tmGetText = FindMethod(textMesh, "get_text", 0);
			if (!api.stringChars)      api.stringChars = (Api::StringCharsFn)GetExport("il2cpp_string_chars");
			if (!api.stringLength)     api.stringLength = (Api::StringLengthFn)GetExport("il2cpp_string_length");

			if (!api.boneGet.fn)       api.boneGet = FindMethod(skinnedMeshRenderer, "get_bones", 0);
			if (!api.trGetParent.fn)   api.trGetParent = FindMethod(transform, "get_parent", 0);

			// NOTE: this build has two 4-parameter Linecast overloads (see chat). Resolving by argc alone can
			// pick the wrong one. Test this feature before relying on it.
			if (!api.physLinecast.fn)      api.physLinecast = FindMethod(physicsClass, "Linecast", 4);
			if (!api.compGetGameObject.fn) api.compGetGameObject = FindMethod(component, "get_gameObject", 0);
			if (!api.goGetLayer.fn)        api.goGetLayer = FindMethod(gameObjectClass, "get_layer", 0);

			if (!api.stringNew) api.stringNew = (Api::StringNewFn)GetExport("il2cpp_string_new");
			if (!api.gcNew)      api.gcNew = (Api::GcNewFn)GetExport("il2cpp_gchandle_new");
			if (!api.gcGet)      api.gcGet = (Api::GcGetFn)GetExport("il2cpp_gchandle_get_target");
			if (!api.gcFree)     api.gcFree = (Api::GcFreeFn)GetExport("il2cpp_gchandle_free");

			api.ok = api.camMain.fn && api.camW2S.fn && api.trPos.fn;
			api.boundsOk = api.colBounds.fn != nullptr;
			api.chamsOk = api.shaderFind.fn && api.matGetShader.fn && api.matSetShader.fn && api.matGetColor.fn &&
				api.matSetColor.fn && api.matSetInt.fn && api.rendGetMaterials.fn && api.stringNew && api.gcNew && api.gcGet && api.gcFree;
			api.aimOk = api.camMain.fn && api.trPos.fn && api.compGetTransform.fn && api.trGetRot.fn && api.trSetRot.fn;
			api.teamOk = api.objAlive.fn && api.dmgIsEnemy.fn && api.offDamageable != 0;
			api.namesOk = api.tmGetText.fn && api.stringChars && api.stringLength;
			api.skeletonOk = api.boneGet.fn && api.trGetParent.fn;
			api.visibleOk = api.physLinecast.fn && api.compGetGameObject.fn && api.goGetLayer.fn;
			api.healthOk = api.dmgMaxHealth.fn != nullptr;
			return api;
		}
	}

	// ------------------------------------------------------------------------------------------------
	// Team check through the game's own test: every Player_move_c owns a PlayerDamageable (dump: field at 0x778,
	// obfuscated name, found here by its type), and PlayerDamageable.IsEnemyTo(Player_move_c) (dump: RVA 0x213CEB0)
	// is what the game itself uses to decide who can hurt whom. In free-for-all it reports everyone as an enemy.
	// ------------------------------------------------------------------------------------------------
	namespace Team
	{
		inline void* g_local = nullptr; // my own Player_move_c, set by CollectImpl; liveness-checked before use

		inline void Say(const char* msg) { Logger::Info("{}", msg); }

		// FIX: g_local used to survive across a match boundary. If the game reuses Player_move_c instances
		// between matches (object pooling), a stale g_local pointer can keep pointing at a now-repurposed
		// object. Reset it here, on the clean "new match" signal the game already gives us.
		inline void OnAwake(void* tc)
		{
			if (!tc) return;
			g_local = nullptr;
			g_isMeLogBudget = 8; // fresh diagnostic budget for the new match
			Say("TeamCheck: TeamController created (match start), local player reset");
		}

		inline void OnDestroy(void* tc)
		{
			(void)tc;
		}

		inline unsigned g_nMate = 0, g_nEnemy = 0, g_nUnknown = 0;

		inline void Report(Unity::Api& api)
		{
			static ULONGLONG last = 0;
			const ULONGLONG now = GetTickCount64();
			if (now - last < 3000) return;
			last = now;

			char buf[200];
			snprintf(buf, sizeof(buf), "TeamCheck: damageable field 0x%X (dump 0x778), owner field 0x%X (dump 0x20), last 3s: mates %u, enemies %u, unknown %u",
				api.offDamageable, api.offDmgOwner, g_nMate, g_nEnemy, g_nUnknown);
			Say(buf);
			g_nMate = g_nEnemy = g_nUnknown = 0;
		}

		inline bool IsMate(Unity::Api& api, void* player)
		{
			static bool saidUnavailable = false, saidNoLocal = false, saidOwnerMismatch = false;

			Report(api);

			if (!api.teamOk)
			{
				if (!saidUnavailable)
				{
					saidUnavailable = true;
					char buf[160];
					snprintf(buf, sizeof(buf), "TeamCheck: unavailable (IsEnemyTo %s, damageable field 0x%X)",
						api.dmgIsEnemy.fn ? "found" : "missing", api.offDamageable);
					Say(buf);
				}
				g_nUnknown++;
				return false;
			}

			if (g_local && !api.Alive(g_local)) g_local = nullptr;
			if (!g_local)
			{
				if (!saidNoLocal) { saidNoLocal = true; Say("TeamCheck: my own player has not been identified yet"); }
				g_nUnknown++;
				return false;
			}
			saidNoLocal = false;
			if (player == g_local) return false;

			void* dmg = *reinterpret_cast<void**>((char*)player + api.offDamageable);
			if (!dmg || !api.Alive(dmg)) { g_nUnknown++; return false; }

			if (api.offDmgOwner && *reinterpret_cast<void**>((char*)dmg + api.offDmgOwner) != player)
			{
				if (!saidOwnerMismatch) { saidOwnerMismatch = true; Say("TeamCheck: PlayerDamageable does not point back to its player, wrong field resolved"); }
				g_nUnknown++;
				return false;
			}

			const bool enemy = api.IsEnemyTo(dmg, g_local);
			if (enemy) g_nEnemy++; else g_nMate++;
			return !enemy;
		}

		inline bool IsEnemy(Unity::Api& api, void* player, bool teamCheckEnabled)
		{
			if (!teamCheckEnabled) return true;
			return !IsMate(api, player);
		}
	}

	// ------------------------------------------------------------------------------------------------
	// Chams: swap the player's materials to Hidden/Internal-Colored with ZTest = Always (draws through walls).
	// ------------------------------------------------------------------------------------------------
	namespace Chams
	{
		struct Rec { Unity::Il2CppGCHandle matHandle; Unity::Il2CppGCHandle shaderHandle; Unity::Color color; };

		inline std::unordered_map<void*, Rec> g_recs;
		inline std::unordered_map<void*, ULONGLONG> g_lastScan;
		inline void* g_shader = nullptr;
		inline Unity::Il2CppGCHandle g_shaderHandle = nullptr;
		inline bool g_shaderTried = false;
		inline ULONGLONG g_lastPrune = 0;

		inline Unity::Color CurrentColor()
		{
			return Unity::Color{ Colors::m_fChams[0], Colors::m_fChams[1], Colors::m_fChams[2], 1.0f };
		}

		inline bool EnsureShader(Unity::Api& api)
		{
			if (g_shader && api.Alive(g_shader)) return true;

			if (g_shader)
			{
				api.GcFree(g_shaderHandle);
				g_shader = nullptr;
				g_shaderHandle = 0;
				g_shaderTried = false;
			}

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
				if (orig && api.Alive(orig)) api.MatSetShader(mat, orig);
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

		inline void Process(Unity::Api& api, IL2CPP::Object* player, bool want)
		{
			if (!api.chamsOk) return;
			if (want && !EnsureShader(api)) return;

			ULONGLONG now = GetTickCount64();
			ULONGLONG& last = g_lastScan[player];
			if (now - last < 1000) return;
			last = now;

			uint32_t offs[4] = {
				ResolveOffset("Player_move_c", "playerBodyRenderer"),
				ResolveOffset("Player_move_c", "playerHeadRenderer"),
				ResolveOffset("Player_move_c", "playerArmsRenderer"),
				ResolveOffset("Player_move_c", "playerLegsRenderer")
			};

			const Unity::Color chamsColor = CurrentColor();

			for (int k = 0; k < 4; k++)
			{
				if (!offs[k]) continue;
				void* rend = *reinterpret_cast<void**>((char*)player + offs[k]);
				if (!rend || !api.Alive(rend)) continue;

				void* arr = api.RendGetMaterials(rend);
				if (!arr) continue;
				uint64_t count = *reinterpret_cast<uint64_t*>((char*)arr + 0x18);
				if (count == 0 || count > 16) continue;

				for (uint64_t i = 0; i < count; i++)
				{
					void* mat = *reinterpret_cast<void**>((char*)arr + 0x20 + 8 * i);
					if (!mat || !api.Alive(mat)) continue;

					auto it = g_recs.find(mat);
					if (want)
					{
						if (it != g_recs.end())
						{
							api.MatSetShader(mat, g_shader);
							api.MatSetColor(mat, chamsColor);
							api.MatSetInt(mat, "_ZTest", 8);
							api.MatSetQueue(mat, 4000);
							continue;
						}
						void* orig = api.MatGetShader(mat);
						if (!orig || orig == g_shader) continue;

						Rec r;
						r.color = api.MatGetColor(mat);
						r.matHandle = api.GcNew(mat);
						r.shaderHandle = api.GcNew(orig);

						api.MatSetShader(mat, g_shader);
						api.MatSetColor(mat, chamsColor);
						api.MatSetInt(mat, "_ZTest", 8);
						api.MatSetQueue(mat, 4000);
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
	// Skeleton: cached (bone, parentBone) pairs per player, both ends taken from the union of all 4 body-part
	// renderers' get_bones(). Rebuilt only when a bone goes stale, throttled to one attempt per 2 seconds.
	// ------------------------------------------------------------------------------------------------
	namespace Skeleton
	{
		inline std::unordered_map<void*, std::vector<std::pair<void*, void*>>> g_links;
		inline std::unordered_map<void*, ULONGLONG> g_lastAttempt;
		constexpr size_t kMaxBones = 64;

		inline void Build(Unity::Api& api, void* player)
		{
			std::vector<void*> bones;
			std::unordered_set<void*> seen;

			uint32_t offs[4] = {
				ResolveOffset("Player_move_c", "playerBodyRenderer"),
				ResolveOffset("Player_move_c", "playerHeadRenderer"),
				ResolveOffset("Player_move_c", "playerArmsRenderer"),
				ResolveOffset("Player_move_c", "playerLegsRenderer")
			};

			for (uint32_t off : offs)
			{
				if (!off || bones.size() >= kMaxBones) continue;
				void* rend = *reinterpret_cast<void**>((char*)player + off);
				if (!rend || !api.Alive(rend)) continue;

				void* arr = api.GetBones(rend);
				if (!arr) continue;
				uint64_t count = *reinterpret_cast<uint64_t*>((char*)arr + 0x18);
				if (count == 0 || count > kMaxBones) continue;

				for (uint64_t i = 0; i < count && bones.size() < kMaxBones; i++)
				{
					void* bone = *reinterpret_cast<void**>((char*)arr + 0x20 + 8 * i);
					if (bone && api.Alive(bone) && seen.insert(bone).second)
						bones.push_back(bone);
				}
			}

			if (bones.empty()) return; // leaves g_links without an entry; g_lastAttempt throttles the next try

			std::vector<std::pair<void*, void*>> links;
			for (void* bone : bones)
			{
				void* parent = api.GetParent(bone);
				if (parent && seen.count(parent))
					links.emplace_back(bone, parent);
			}
			g_links[player] = std::move(links);
		}

		inline void CollectSegments(Unity::Api& api, void* cam, void* player, std::vector<std::array<float, 4>>& out)
		{
			auto it = g_links.find(player);
			if (it == g_links.end())
			{
				ULONGLONG now = GetTickCount64();
				ULONGLONG& last = g_lastAttempt[player];
				if (now - last < 2000) return;
				last = now;
				Build(api, player);
				it = g_links.find(player);
				if (it == g_links.end()) return;
			}

			for (const auto& link : it->second)
			{
				void* bone = link.first;
				void* parent = link.second;
				if (!api.Alive(bone) || !api.Alive(parent)) { g_links.erase(player); return; }
				IL2CPP::Vector3 s1 = api.W2S(cam, api.GetPos(bone));
				IL2CPP::Vector3 s2 = api.W2S(cam, api.GetPos(parent));
				if (s1.z <= 0.0f || s2.z <= 0.0f) continue;
				out.push_back({ s1.x, s1.y, s2.x, s2.y });
			}
		}
	}

	// Confirmed engine constant (UnityEngine.QueryTriggerInteraction), not a dump-specific guess:
	// UseGlobal = 0, Ignore = 1, Collide = 2.
	// The overload this resolves to is NOT confirmed -- see the note in the Get() function.
	inline bool IsTargetVisible(Unity::Api& api, void* cam, void* localPlayer, void* targetPlayer, IL2CPP::Vector3 headWorld)
	{
		void* camTr = api.CompTransform(cam);
		if (!camTr) return true; // can't test, don't block the aim over an unrelated failure

		IL2CPP::Vector3 camPos = api.GetPos(camTr);
		int32_t targetLayer = api.GetLayer(targetPlayer);
		int32_t localLayer = localPlayer ? api.GetLayer(localPlayer) : -1;

		int32_t mask = ~0;
		mask &= ~(1 << 2); // built-in "Ignore Raycast" layer
		if (targetLayer >= 0 && targetLayer < 32) mask &= ~(1 << targetLayer);
		if (localLayer >= 0 && localLayer < 32) mask &= ~(1 << localLayer);

		static bool loggedMask = false;
		if (!loggedMask)
		{
			loggedMask = true;
			char buf[160];
			snprintf(buf, sizeof(buf), "VisibleCheck: layer mask 0x%X (targetLayer %d, localLayer %d) -- confirm this excludes the right layers",
				(unsigned)mask, targetLayer, localLayer);
			Logger::Info("{}", buf);
		}

		return !api.Linecast(camPos, headWorld, mask, 1 /* QueryTriggerInteraction.Ignore */);
	}

	// ------------------------------------------------------------------------------------------------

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
		if (!api.ok) { Diag::Hit(Diag::NoApi); return; }

		const bool wantEspVisual = Variables::Visuals::m_bESP || Variables::Visuals::m_bLines ||
			Variables::Visuals::m_bNames || Variables::Visuals::m_bSkeleton || Variables::Visuals::m_bHealth;
		const bool wantChams = Variables::Visuals::m_bChams;
		const bool wantAim = Variables::Aim::m_bAimbot || Variables::Aim::m_bSilentAim;

		static bool loggedHealthGate = false;
		if (Variables::Visuals::m_bHealth && !loggedHealthGate)
		{
			loggedHealthGate = true;
			Logger::Info("{}", "Health ESP: current-health comes from a derived RVA, not a confirmed one. Bars stay "
				"hidden until HealthGate sees a sustained run of plausible (0..50) reads, and even then that only "
				"rules out a wrong offset -- compare one bar against that player's real HUD HP once to be sure.");
		}

		if (!wantChams) Chams::RevertAll(api);
		if (!wantEspVisual && !wantChams && !wantAim) return;

		uint32_t offBody = ResolveOffset("Player_move_c", "myPlayerTransform");   // 0x488
		uint32_t offHead = ResolveOffset("Player_move_c", "PlayerHeadTransform"); // 0x540
		uint32_t offView = ResolveOffset("Player_move_c", "photonView");          // 0x4D0
		uint32_t offBodyCol = ResolveOffset("Player_move_c", "bodyCollayder");    // CapsuleCollider (sic)
		uint32_t offHeadCol = ResolveOffset("Player_move_c", "headCollider");     // BoxCollider
		uint32_t offSkin = ResolveOffset("Player_move_c", "mySkinName");         // SkinName
		uint32_t offSkinMine = ResolveOffset("SkinName", "isMine");               // bool
		uint32_t offNick = ResolveOffset("Player_move_c", "nickLabel");          // TextMesh, 0x4A8
		if (!offBody) { Diag::Hit(Diag::NoOffset); return; }

		auto field = [&](uint32_t off) -> void*
			{
				return off ? *reinterpret_cast<void**>((uint64_t)player + off) : nullptr;
			};

		void* body = field(offBody);
		if (!body || !api.Alive(body)) { Diag::Hit(Diag::NoBody); return; }

		// FIX: photonView.isMine is checked first now, not mySkinName.isMine. If this game pools Player_move_c
		// instances between matches, a leftover true value on one of these two flags on a reused object is the
		// likely cause of everyone looking like "me" right after a match join. photonView is Photon's own field,
		// so it should recover from a reused object fastest; which flag actually trips is logged for a few hits
		// after each match start so the next log says whether this alone was enough.
		bool isMe = false;
		bool viewChecked = false, viewMine = false;
		bool skinChecked = false, skinMine = false;
		{
			void* view = field(offView);
			if (view && api.Alive(view))
			{
				viewChecked = true;
				viewMine = api.IsMine(view);
				if (viewMine) isMe = true;
			}
			if (!isMe)
			{
				void* skin = field(offSkin);
				if (skin && offSkinMine && api.Alive(skin))
				{
					skinChecked = true;
					skinMine = *reinterpret_cast<bool*>((char*)skin + offSkinMine);
					if (skinMine) isMe = true;
				}
			}
		}
		if (isMe)
		{
			int budget = g_isMeLogBudget.load();
			if (budget > 0)
			{
				g_isMeLogBudget.fetch_sub(1);
				char buf[160];
				snprintf(buf, sizeof(buf), "Esp: isMe tripped by %s (view checked=%d mine=%d, skin checked=%d mine=%d) player=%p",
					viewMine ? "photonView.isMine" : (skinMine ? "mySkinName.isMine" : "?"),
					viewChecked, viewMine, skinChecked, skinMine, player);
				Logger::Info("{}", buf);
			}
			Team::g_local = player;
			Diag::Hit(Diag::Me);
			return;
		}

		const bool espIsEnemy = Team::IsEnemy(api, player, Variables::Visuals::m_bTeamCheck);
		const bool aimIsEnemy = Team::IsEnemy(api, player, Variables::Aim::m_bTeamCheck);
		const bool mate = !espIsEnemy || !aimIsEnemy;
		const bool hideVisuals = Variables::Visuals::m_bTeamCheck && !espIsEnemy;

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
		if (!wantEspVisual && !wantAim) return;

		// Names: just a string read, no camera needed. Positioned relative to the box in Draw().
		bool hasName = false;
		std::string nameStr;
		if (Variables::Visuals::m_bNames && api.namesOk && offNick)
		{
			void* tm = field(offNick);
			if (tm && api.Alive(tm))
			{
				void* strObj = api.GetText(tm);
				if (strObj)
				{
					nameStr = StripTags(api.GetString(strObj));
					hasName = !nameStr.empty();
				}
			}
			static int nameDiag = 0;
			if (hasName && nameDiag < 5) { nameDiag++; Logger::Info("Esp: nickLabel raw -> \"{}\"", nameStr); }
		}

		// Health: current value through the derived RVA (gated), max value through the confirmed-by-name
		// PlayerDamageable.get_maxHealth(). Both go through the same offDamageable field the team check uses,
		// so a player whose PlayerDamageable can't be reached simply doesn't get a health bar that frame.
		bool hasHealth = false;
		float healthVal = 0.0f, maxHealthVal = 0.0f;
		if (Variables::Visuals::m_bHealth)
		{
			const float rawHealth = api.CurHealth(player);
			if (HealthGate::Accept(rawHealth))
			{
				HealthGate::LogSample(rawHealth);

				void* dmg = api.offDamageable ? field(api.offDamageable) : nullptr;
				const bool dmgAlive = dmg && api.Alive(dmg);
				maxHealthVal = (dmgAlive && api.healthOk) ? api.MaxHealth(dmg) : 0.0f;

				if (maxHealthVal > 0.0f)
				{
					healthVal = rawHealth;
					hasHealth = true;
				}
			}
		}

		void* cam = api.GetMain();
		if (!cam || !api.Alive(cam)) { Diag::Hit(Diag::NoCamera); return; }

		void* headT = field(offHead);
		if (headT && !api.Alive(headT)) headT = nullptr;

		std::vector<std::array<float, 4>> skelLines;
		if (Variables::Visuals::m_bSkeleton && api.skeletonOk)
			Skeleton::CollectSegments(api, cam, player, skelLines);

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
					if (b.extents.x + b.extents.y + b.extents.z < 0.05f) return;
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
			IL2CPP::Vector3 foot = api.GetPos(body);
			float topY = (headT ? api.GetPos(headT).y : foot.y + 1.8f) + 0.25f;
			float botY = foot.y < topY - 1.9f ? foot.y : topY - 1.9f;
			mn = IL2CPP::Vector3{ foot.x - 0.45f, botY, foot.z - 0.45f };
			mx = IL2CPP::Vector3{ foot.x + 0.45f, topY, foot.z + 0.45f };
		}

		float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
		for (int i = 0; i < 8; i++)
		{
			IL2CPP::Vector3 p{ (i & 1) ? mx.x : mn.x, (i & 2) ? mx.y : mn.y, (i & 4) ? mx.z : mn.z };
			IL2CPP::Vector3 s = api.W2S(cam, p);
			if (s.z <= 0.0f)
			{
				Diag::Hit(Diag::Behind);
				std::lock_guard<std::mutex> lock(g_lock);
				g_entries.erase(player);
				return;
			}
			if (s.x < minX) minX = s.x; if (s.x > maxX) maxX = s.x;
			if (s.y < minY) minY = s.y; if (s.y > maxY) maxY = s.y;
		}

		IL2CPP::Vector3 centre{ (mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f };
		IL2CPP::Vector3 sCentre = api.W2S(cam, centre);
		if (sCentre.z < 1.5f) { Diag::Hit(Diag::TooClose); return; }

		Entry e;
		e.minX = minX; e.minY = minY; e.maxX = maxX; e.maxY = maxY;
		e.depth = sCentre.z;
		e.camW = (float)api.PixW(cam);
		e.camH = (float)api.PixH(cam);
		e.time = GetTickCount64();
		e.mate = mate;
		e.hasAim = false; e.aimX = 0.0f; e.aimY = 0.0f; e.aimWorld = IL2CPP::Vector3{ 0, 0, 0 };
		e.visible = true;
		e.hasName = hasName;
		e.name = std::move(nameStr);
		e.skelLines = std::move(skelLines);
		e.hasHealth = hasHealth;
		e.health = healthVal;
		e.maxHealth = maxHealthVal;
		if (e.camW <= 0.0f || e.camH <= 0.0f) { Diag::Hit(Diag::NoScreen); return; }

		if (wantAim && aimIsEnemy)
		{
			IL2CPP::Vector3 aimW = headT ? api.GetPos(headT) : IL2CPP::Vector3{ centre.x, mx.y - 0.3f, centre.z };
			IL2CPP::Vector3 sA = api.W2S(cam, aimW);
			if (sA.z > 0.0f)
			{
				e.hasAim = true;
				e.aimX = sA.x; e.aimY = sA.y;
				e.aimWorld = aimW;
				if (Variables::Aim::m_bVisibleCheck && api.visibleOk)
					e.visible = IsTargetVisible(api, cam, Team::g_local, player, aimW);
			}
		}

		Diag::Hit(Diag::Stored);
		std::lock_guard<std::mutex> lock(g_lock);
		g_entries[player] = e;
	}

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

	inline void Draw()
	{
		ImVec2 disp = ImGui::GetIO().DisplaySize;
		g_dispW = disp.x;
		g_dispH = disp.y;
		g_menuOpen = ImGui::GetIO().MouseDrawCursor;

		if (!Variables::Visuals::m_bESP && !Variables::Visuals::m_bLines &&
			!Variables::Visuals::m_bNames && !Variables::Visuals::m_bSkeleton && !Variables::Visuals::m_bHealth) return;

		std::vector<Entry> list;
		{
			std::lock_guard<std::mutex> lock(g_lock);
			ULONGLONG now = GetTickCount64();
			for (auto it = g_entries.begin(); it != g_entries.end();)
			{
				if (now - it->second.time > 300) it = g_entries.erase(it);
				else { list.push_back(it->second); ++it; }
			}
		}
		if (list.empty()) return;

		ImDrawList* dl = ImGui::GetBackgroundDrawList();

		const ImU32 boxCol = ImGui::ColorConvertFloat4ToU32(ImVec4(Colors::m_fBox[0], Colors::m_fBox[1], Colors::m_fBox[2], Colors::m_fBox[3]));
		const ImU32 boxOutline = ImGui::ColorConvertFloat4ToU32(ImVec4(0.0f, 0.0f, 0.0f, Colors::m_fBox[3]));
		const ImU32 lineCol = ImGui::ColorConvertFloat4ToU32(ImVec4(Colors::m_fLine[0], Colors::m_fLine[1], Colors::m_fLine[2], Colors::m_fLine[3]));
		const ImU32 skelCol = ImGui::ColorConvertFloat4ToU32(ImVec4(Colors::m_fSkeleton[0], Colors::m_fSkeleton[1], Colors::m_fSkeleton[2], Colors::m_fSkeleton[3]));
		const ImU32 healthCol = ImGui::ColorConvertFloat4ToU32(ImVec4(Colors::m_fHealth[0], Colors::m_fHealth[1], Colors::m_fHealth[2], Colors::m_fHealth[3]));
		const ImU32 healthBgCol = ImGui::ColorConvertFloat4ToU32(ImVec4(Colors::m_fHealthBg[0], Colors::m_fHealthBg[1], Colors::m_fHealthBg[2], Colors::m_fHealthBg[3]));

		for (const Entry& e : list)
		{
			if (Variables::Visuals::m_bTeamCheck && e.mate) continue;

			float sx = disp.x / e.camW, sy = disp.y / e.camH;
			float l = e.minX * sx, r = e.maxX * sx;
			float t = disp.y - e.maxY * sy;
			float b = disp.y - e.minY * sy;

			if (b - t < 4.0f) continue;
			float cx = (l + r) * 0.5f;

			if (Variables::Visuals::m_bESP)
			{
				ImVec2 bmin(l, t), bmax(r, b);
				dl->AddRect(bmin, bmax, boxOutline, 0.0f, 0, 3.0f);
				dl->AddRect(bmin, bmax, boxCol, 0.0f, 0, 1.5f);

				char buf[16];
				snprintf(buf, sizeof(buf), "%dm", (int)e.depth);
				dl->AddText(ImVec2(cx - 12.0f, t - 14.0f), IM_COL32(255, 255, 255, 255), buf);
			}
			if (Variables::Visuals::m_bLines)
				dl->AddLine(ImVec2(disp.x * 0.5f, disp.y), ImVec2(cx, b), lineCol, 1.0f);

			if (Variables::Visuals::m_bSkeleton)
			{
				for (const auto& seg : e.skelLines)
				{
					ImVec2 a(seg[0] * sx, disp.y - seg[1] * sy);
					ImVec2 b2(seg[2] * sx, disp.y - seg[3] * sy);
					dl->AddLine(a, b2, skelCol, 1.5f);
				}
			}

			// Health bar: a thin vertical strip just left of the box, same layout style as the body-aim
			// box/skeleton above it. Only drawn once HealthGate trusts the reads (Entry::hasHealth), so a wrong
			// offset shows nothing instead of a wrong number.
			if (Variables::Visuals::m_bHealth && e.hasHealth && e.maxHealth > 0.0f)
			{
				const float barW = 4.0f;
				const float barGap = 3.0f;
				ImVec2 barMin(l - barGap - barW, t);
				ImVec2 barMax(l - barGap, b);

				float pct = e.health / e.maxHealth;
				pct = pct < 0.0f ? 0.0f : (pct > 1.0f ? 1.0f : pct);
				float fillTop = barMax.y - (barMax.y - barMin.y) * pct;

				dl->AddRectFilled(barMin, barMax, healthBgCol);
				dl->AddRectFilled(ImVec2(barMin.x, fillTop), barMax, healthCol);
				dl->AddRect(barMin, barMax, boxOutline, 0.0f, 0, 1.0f);
			}

			if (Variables::Visuals::m_bNames && e.hasName)
			{
				ImVec2 nameSz = ImGui::CalcTextSize(e.name.c_str());
				dl->AddText(ImVec2(cx - nameSz.x * 0.5f, t - 28.0f), IM_COL32(255, 255, 255, 255), e.name.c_str());
			}
		}
	}
}