#pragma once
// Aimbot and silent aim. Both use the targets Esp::Collect stores each frame (head position + screen position).
//
// FOV logic: a target only counts if its head is inside the circle drawn around the screen centre, where the
// circle radius is the "Aimbot FOV" slider in pixels. Among those, the one closest to the crosshair wins.
//
// Aimbot:     moves the real mouse a little each frame toward the target's head (like a hand would), so it works
//             no matter how the game stores its look direction. Active while kAimKey is held and the menu is closed.
//             The mouse speed is learned on the fly, kSmooth sets how fast it closes in.
// Silent aim: redirects the game's own shot ray (Camera.ScreenPointToRay) toward the head while firing.
//             Experimental: it only helps if the game builds its shots from that call, and it logs what it sees.

#include "Esp.hpp"

namespace Aim
{
	using Vec3 = IL2CPP::Vector3;
	struct Ray { Vec3 origin; Vec3 direction; };

	// ---- tuning ----
		// Aim key and smoothness come from the menu.
	inline bool AimKeyDown()
	{
		const int k = Variables::Aim::m_iKey;
		return k > 0 && (GetAsyncKeyState(k) & 0x8000) != 0;
	}
	// Share of the remaining distance covered per frame. Slider 1 = almost instant, 100 = very slow.
	inline float Smooth()
	{
		return 1.0f / (1.0f + (float)Variables::Aim::m_iSmooth * 0.15f);
	}
	constexpr float kDeadZonePx = 1.0f;          // closer than this to the head: stop moving
	constexpr float kMaxCountsPerFrame = 70.0f;  // limit for one frame's mouse movement
	constexpr bool kInvertY = false;             // set true if your in-game mouse Y is inverted

	// Set by the WeaponContainer.Fire hook while the original Fire runs.
	inline bool g_inFire = false;

	struct Target
	{
		float aimX, aimY;   // head on screen, camera pixels (Unity coords, y up)
		float camW, camH;
		Vec3 world;         // head in world space
	};

	inline Vec3 Normalize(Vec3 v)
	{
		float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
		if (len < 1e-6f) return Vec3{ 0, 0, 1 };
		return Vec3{ v.x / len, v.y / len, v.z / len };
	}

	// Picks the target closest to the crosshair that is inside the FOV circle. Uses last frame's data.
	inline bool FindTarget(Target& out)
	{
		const float dispH = Esp::g_dispH.load();
		float best = 1e9f;
		bool found = false;

		std::lock_guard<std::mutex> lock(Esp::g_lock);
		const ULONGLONG now = GetTickCount64();
		for (const auto& kv : Esp::g_entries)
		{
			const Esp::Entry& e = kv.second;
			if (now - e.time > 250 || !e.hasAim) continue;
			if (Variables::Aim::m_bTeamCheck && e.mate) continue; // aim team check: never target teammates

			// The slider is in ImGui pixels; the entry is in camera pixels.
			const float scale = dispH > 1.0f ? e.camH / dispH : 1.0f;
			const float radius = (float)Variables::Aim::m_iFov * scale;

			const float dx = e.aimX - e.camW * 0.5f;
			const float dy = e.aimY - e.camH * 0.5f;
			const float d = std::sqrt(dx * dx + dy * dy);
			if (d > radius || d >= best) continue;

			best = d;
			out.aimX = e.aimX; out.aimY = e.aimY;
			out.camW = e.camW; out.camH = e.camH;
			out.world = e.aimWorld;
			found = true;
		}
		return found;
	}

	inline bool GameHasFocus()
	{
		DWORD pid = 0;
		GetWindowThreadProcessId(GetForegroundWindow(), &pid);
		return pid == GetCurrentProcessId(); // never move the mouse while another window is active
	}

	// ------------------------------------------------------------------------------------------------
	// Aimbot
	// ------------------------------------------------------------------------------------------------
	inline void StepImpl()
	{
		static float pxPerCount = 4.0f;              // learned: screen pixels the view moves per mouse count
		static float accX = 0.0f, accY = 0.0f;       // fractions of a count that were not sent yet
		static float lastSentX = 0.0f, lastSentY = 0.0f, lastErrX = 0.0f, lastErrY = 0.0f;
		static bool haveLast = false;

		auto reset = [&]() { haveLast = false; accX = accY = 0.0f; };

		if (!Variables::Aim::m_bAimbot) { reset(); return; }
		if (Esp::g_menuOpen.load()) { reset(); return; }                    // menu is open
		if (!AimKeyDown()) { reset(); return; }                              // key not held
		if (!GameHasFocus()) { reset(); return; }

		Target t;
		if (!FindTarget(t)) { reset(); return; }

		const float errX = t.aimX - t.camW * 0.5f;   // + : head is to the right of the crosshair
		const float errY = t.aimY - t.camH * 0.5f;   // + : head is above the crosshair
		const float ySign = kInvertY ? -1.0f : 1.0f;
		const float smooth = Smooth();

		// Learn how far one mouse count moves the view, from how much the error shrank after the last move.
		if (haveLast)
		{
			if (std::fabs(lastSentX) >= 3.0f)
			{
				float est = (lastErrX - errX) / lastSentX;
				if (est > 0.2f && est < 60.0f) pxPerCount += (est - pxPerCount) * 0.2f;
			}
			if (std::fabs(lastSentY) >= 3.0f)
			{
				float est = ((errY - lastErrY) / lastSentY) * ySign;
				if (est > 0.2f && est < 60.0f) pxPerCount += (est - pxPerCount) * 0.2f;
			}
		}

		float wantX = std::fabs(errX) < kDeadZonePx ? 0.0f : errX * smooth / pxPerCount;
		float wantY = std::fabs(errY) < kDeadZonePx ? 0.0f : (-errY) * smooth / pxPerCount * ySign; // mouse down = positive

		accX += wantX;
		accY += wantY;
		float sx = std::trunc(accX), sy = std::trunc(accY);
		if (sx > kMaxCountsPerFrame) sx = kMaxCountsPerFrame; if (sx < -kMaxCountsPerFrame) sx = -kMaxCountsPerFrame;
		if (sy > kMaxCountsPerFrame) sy = kMaxCountsPerFrame; if (sy < -kMaxCountsPerFrame) sy = -kMaxCountsPerFrame;
		accX -= sx;
		accY -= sy;

		lastSentX = sx; lastSentY = sy;
		lastErrX = errX; lastErrY = errY;
		haveLast = true;

		if (sx != 0.0f || sy != 0.0f)
			mouse_event(MOUSEEVENTF_MOVE, (DWORD)(int)sx, (DWORD)(int)sy, 0, 0);
	}

	// Call once per frame, from the game thread (done for my own player in the Player_move_c.Update hook).
	inline void Step()
	{
		try { StepImpl(); }
		catch (...) {}
	}

	// ------------------------------------------------------------------------------------------------
	// Silent aim: redirect the shot ray
	// ------------------------------------------------------------------------------------------------
	inline Ray Redirect(void* cam, Vec3 pos, Ray r)
	{
		if (!Variables::Aim::m_bSilentAim) return r;
		if (Esp::g_menuOpen.load()) return r;

		const bool firing = g_inFire || (GetAsyncKeyState(VK_LBUTTON) & 0x8000);
		if (!firing) return r;

		Esp::Unity::Api& api = Esp::Unity::Get();
		if (!api.ok) return r;
		void* mainCam = api.GetMain();
		if (!mainCam || cam != mainCam) return r;

		const float w = (float)api.PixW(cam), h = (float)api.PixH(cam);
		if (w <= 0.0f || h <= 0.0f) return r;

		// Diagnostics: the first calls while firing show whether the game builds its shots this way.
		static int diag = 0;
		if (diag < 6)
		{
			diag++;
			Logger::Info("SilentAim: ScreenPointToRay while firing, point=({}, {}) screen=({}, {})", pos.x, pos.y, w, h);
		}

		// Only the crosshair ray, not UI or other rays made with the same camera.
		if (std::fabs(pos.x - w * 0.5f) > 8.0f || std::fabs(pos.y - h * 0.5f) > 8.0f) return r;

		Target t;
		if (!FindTarget(t)) return r;

		static bool logged = false;
		if (!logged) { logged = true; Logger::Info("SilentAim: shot ray redirected"); }

		Vec3 dir = Normalize(Vec3{ t.world.x - r.origin.x, t.world.y - r.origin.y, t.world.z - r.origin.z });
		return Ray{ r.origin, dir };
	}

	inline Ray(*g_scr1_o)(void*, Vec3, void*) = nullptr;
	inline Ray(*g_scr2_o)(void*, Vec3, int, void*) = nullptr;

	inline Ray Scr1(void* cam, Vec3 pos, void* mi)
	{
		Ray r = g_scr1_o(cam, pos, mi);
		try { return Redirect(cam, pos, r); }
		catch (...) { return r; }
	}

	inline Ray Scr2(void* cam, Vec3 pos, int eye, void* mi)
	{
		Ray r = g_scr2_o(cam, pos, eye, mi);
		try { return Redirect(cam, pos, r); }
		catch (...) { return r; }
	}
}