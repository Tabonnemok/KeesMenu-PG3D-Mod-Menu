// NovaMenu.cpp (DrawImGui)
#pragma once

#include "NovaWidgets.hpp"
#include "../Game/Esp.hpp"
extern "C" void ReleaseStaleTrigger();

void InitializeNovaFonts()
{
    if (Fonts::Large) NovaUI::FontBold = Fonts::Large;
}

void Backend::DrawImGui(ID3D11DeviceContext* context, ID3D11RenderTargetView* targetview) const
{
    if (!context || !targetview) return;

    ImGuiIO& io = ImGui::GetIO();
    io.MouseDrawCursor = Features.OpenMenu;

    static bool s_avatarLoaded = false;
    if (!s_avatarLoaded)
    {
        s_avatarLoaded = true;
        ID3D11Device* device = nullptr;
        context->GetDevice(&device);
        if (device)
        {
            int uW, uH;
            NovaUI::LoadTextureFromBytes(device, user, sizeof(user), &NovaUI::UserTexture, &uW, &uH);
            device->Release();
        }
    }

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    using namespace NovaUI;
    const float dt = ImGui::GetIO().DeltaTime;
    GlowTime += dt;

    ImGui::ThemeColor = NovaUI::ThemeColor;

    static bool s_fovColorInit = false;
    if (!s_fovColorInit)
    {
        s_fovColorInit = true;
        Esp::Colors::m_fFov[0] = ThemeColor.x;
        Esp::Colors::m_fFov[1] = ThemeColor.y;
        Esp::Colors::m_fFov[2] = ThemeColor.z;
        Esp::Colors::m_fFov[3] = 0.9f;
    }

    float targetAlpha = Features.OpenMenu ? 1.0f : 0.0f;
    float animSpeed = Features.OpenMenu ? 12.0f : 15.0f;
    MenuAlpha = MenuAlpha + (targetAlpha - MenuAlpha) * ImClamp(animSpeed * dt, 0.0f, 1.0f);
    if (std::abs(MenuAlpha - targetAlpha) < 0.01f) MenuAlpha = targetAlpha;

    CurrentAlpha = MenuAlpha;

    if (MenuAlpha > 0.0f)
    {
        static bool hasInitialized = false;
        if (!hasInitialized && MenuAlpha > 0.99f)
        {
            Variables::Miscellaneous::DumpOfferItemTypesInitial = true;
            Variables::Miscellaneous::m_bAddXP = true;
            hasInitialized = true;
        }
        ImVec2 display = ImGui::GetIO().DisplaySize;
        ImDrawList* bgDl = ImGui::GetBackgroundDrawList();
        bgDl->AddRectFilled(ImVec2(0, 0), display, IM_COL32(0, 0, 5, static_cast<int>(CurrentAlpha * 180)));

        float scaledWidth = S(720.0f), scaledHeight = S(540.0f), scaledRounding = S(12.0f);
        if (WindowPos.x < 0 || WindowPos.y < 0) WindowPos = ImVec2((display.x - scaledWidth) * 0.5f, (display.y - scaledHeight) * 0.5f);

        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, CurrentAlpha);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, scaledRounding);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, S(ImVec2(6, 6)));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::ColorConvertU32ToFloat4(ColBg()));

        ImGui::SetNextWindowSize(ImVec2(scaledWidth, scaledHeight));
        ImGui::SetNextWindowPos(WindowPos, ImGuiCond_Always);

        if (ImGui::Begin("##NovaMenu", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
        {
            ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
            ImDrawList* dl = ImGui::GetWindowDrawList();

            ImVec2 mousePos = ImGui::GetMousePos();
            float sidebarW = S(115.0f), topBarH = S(52.0f), topBarPad = S(10.0f);

            float pad = S(10.0f);
            float sidebarX = wp.x + pad;
            float contentX = sidebarX + sidebarW + pad;
            float contentW = ws.x - sidebarW - pad * 3;
            float panelGap = S(10.0f);
            float panelW = (contentW - panelGap) * 0.5f;

            bool inDragArea = (mousePos.x >= wp.x && mousePos.x <= wp.x + sidebarW + topBarPad && mousePos.y >= wp.y && mousePos.y <= wp.y + ws.y) ||
                (mousePos.x >= wp.x + sidebarW && mousePos.x <= wp.x + ws.x && mousePos.y >= wp.y && mousePos.y <= wp.y + topBarPad + topBarH + topBarPad);

            if (inDragArea && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsAnyItemHovered() && !ImGui::IsPopupOpen((ImGuiID)0, ImGuiPopupFlags_AnyPopupId))
            {
                IsDragging = true;
                DragOffset = ImVec2(mousePos.x - wp.x, mousePos.y - wp.y);
            }
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) IsDragging = false;
            if (IsDragging)
            {
                ImVec2 newPos = ImVec2(mousePos.x - DragOffset.x, mousePos.y - DragOffset.y);
                ImGuiViewport* vp = ImGui::GetMainViewport();
                WindowPos = ImVec2(ImClamp(newPos.x, vp->Pos.x - ws.x + S(50.0f), vp->Pos.x + vp->Size.x - S(50.0f)), ImClamp(newPos.y, vp->Pos.y, vp->Pos.y + vp->Size.y - S(50.0f)));
            }

            float glowPulse = 0.85f + 0.15f * sinf(GlowTime * 2.0f);
            bgDl->AddShadowRect(ImVec2(wp.x + S(6), wp.y + S(6)), ImVec2(wp.x + ws.x - S(6), wp.y + ws.y - S(6)),
                ImGui::ColorConvertFloat4ToU32(ImVec4(ThemeColor.x * glowPulse * 1.3f, ThemeColor.y * glowPulse * 1.3f, ThemeColor.z * glowPulse * 1.3f, 0.6f * CurrentAlpha)),
                S(70.0f), ImVec2(0, S(4.0f)), ImDrawFlags_RoundCornersAll, scaledRounding);

            ImVec2 topBarY(wp.y + topBarPad, wp.y + topBarPad + topBarH);

            ImVec2 topLeftMin(sidebarX, topBarY.x);
            ImVec2 topLeftMax(sidebarX + sidebarW, topBarY.y);
            dl->AddRectFilled(topLeftMin, topLeftMax, ColTopBar(), S(10.0f));

            ImVec2 topMidMin(contentX, topBarY.x);
            ImVec2 topMidMax(contentX + panelW, topBarY.y);
            dl->AddRectFilled(topMidMin, topMidMax, ColTopBar(), S(10.0f));

            {
                float avatarSize = S(34.0f);
                float padLeft = S(14.0f);
                float centerY = topMidMin.y + (topBarH - avatarSize) * 0.5f;

                ImVec2 avMin(topMidMin.x + padLeft, centerY);
                ImVec2 avMax(avMin.x + avatarSize, avMin.y + avatarSize);
                ImVec2 avCenter = ImVec2(avMin.x + avatarSize * 0.5f, avMin.y + avatarSize * 0.5f);

                if (NovaUI::UserTexture) {
                    dl->AddImageRounded(NovaUI::UserTexture, avMin, avMax, ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, (int)(255 * CurrentAlpha)), avatarSize * 0.5f);
                }
                else {
                    dl->AddCircleFilled(avCenter, avatarSize * 0.5f, ColTheme());
                    dl->AddText(GetFontBold(), FontSize(), ImVec2(avCenter.x - S(5), avCenter.y - S(8)), IM_COL32(255, 255, 255, 255), "L");
                }
                dl->AddCircle(avCenter, (avatarSize * 0.5f) + S(1.0f), ColTheme(), 0, S(1.5f));

                float textX = avMax.x + S(10.0f);
                const char* uName = "Kees";
                const char* uExpiry = "Expiry 6/06/2048";
                float fs = FontSize();

                ImVec2 nameSz = GetFontBold()->CalcTextSizeA(fs, FLT_MAX, 0.0f, uName);
                float textTotalH = nameSz.y + S(14.0f);
                float textStartY = topMidMin.y + (topBarH - textTotalH) * 0.5f;

                dl->AddText(GetFontBold(), fs, ImVec2(textX, textStartY + S(1)), ColText(), uName);
                dl->AddText(GetFont(), fs * 0.85f, ImVec2(textX, textStartY + nameSz.y + S(2)), ColTextDim(), uExpiry);
            }

            ImVec2 topRightMin(contentX + panelW + panelGap, topBarY.x);
            ImVec2 topRightMax(contentX + panelW + panelGap + panelW, topBarY.y);
            dl->AddRectFilled(topRightMin, topRightMax, ColTopBar(), S(10.0f));

            {
                float btnSize = S(32.0f);
                float spacing = S(6.0f);
                float rightMargin = S(14.0f);
                float currentX = topRightMax.x - rightMargin;
                float fs = FontSize();

                auto DrawBtn = [&](const char* icon, bool active, auto onClick) {
                    currentX -= btnSize;
                    ImVec2 btnMin(currentX, topRightMin.y + (topBarH - btnSize) * 0.5f);
                    ImVec2 btnMax(btnMin.x + btnSize, btnMin.y + btnSize);

                    bool hovered = ImGui::IsMouseHoveringRect(btnMin, btnMax);

                    if (hovered || active)
                        dl->AddRectFilled(btnMin, btnMax, ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.08f)), S(8.0f));

                    ImVec2 tSz = ImGui::CalcTextSize(icon);
                    dl->AddText(ImVec2(btnMin.x + (btnSize - tSz.x) * 0.5f, btnMin.y + (btnSize - tSz.y) * 0.5f),
                        (hovered || active) ? ColTheme() : ColText(), icon);

                    if (hovered && ImGui::IsMouseClicked(0)) onClick();
                    currentX -= spacing;
                    };

                DrawBtn(ICON_FA_GEAR, ActiveTab == 2, [&]() { ActiveTab = 2; });
                DrawBtn(ICON_FA_COMMENT_DOTS, false, [&]() { ShellExecuteA(NULL, "open", "https://discord.gg/XWqv6DhKz5", NULL, NULL, SW_SHOWNORMAL); });
                DrawBtn(ICON_FA_ROTATE_RIGHT, false, [&]() { Variables::Websocket::m_bReloadSocket = true; });

                currentX -= S(4.0f);
                float sepH = S(20.0f);
                dl->AddLine(ImVec2(currentX, topRightMin.y + (topBarH - sepH) * 0.5f),
                    ImVec2(currentX, topRightMin.y + (topBarH + sepH) * 0.5f), ColSeparator(), S(1.0f));
                currentX -= S(12.0f);

                char fpsBuf[32];
                snprintf(fpsBuf, 32, "%d FPS", (int)ImGui::GetIO().Framerate);
                ImVec2 fpsSz = GetFont()->CalcTextSizeA(fs, FLT_MAX, 0.0f, fpsBuf);
                currentX -= fpsSz.x;
                dl->AddText(GetFont(), fs, ImVec2(currentX, topRightMin.y + (topBarH - fpsSz.y) * 0.5f), ColTextDim(), fpsBuf);

                currentX -= S(12.0f);
                dl->AddLine(ImVec2(currentX, topRightMin.y + (topBarH - sepH) * 0.5f),
                    ImVec2(currentX, topRightMin.y + (topBarH + sepH) * 0.5f), ColSeparator(), S(1.0f));
                currentX -= S(12.0f);

                const char* verStr = "V1.3";
                ImVec2 verSz = GetFont()->CalcTextSizeA(fs, FLT_MAX, 0.0f, verStr);
                currentX -= verSz.x;
                dl->AddText(GetFont(), fs, ImVec2(currentX, topRightMin.y + (topBarH - verSz.y) * 0.5f), ColTextDim(), verStr);
            }

            float logoScale = 1.8f;
            float logoSize = FontSize() * logoScale;
            float logoY = topLeftMin.y + (topBarH - logoSize) * 0.5f;

            dl->AddText(GetFontBold(), logoSize, ImVec2(topLeftMin.x + S(16), logoY + S(2)), IM_COL32(0, 0, 0, 100), "Kees");
            dl->AddText(GetFontBold(), logoSize, ImVec2(topLeftMin.x + S(14), logoY), ColLogo(), "Kees");

            float NovaW = ImGui::CalcTextSize("Kees").x * Scale() * logoScale;
            float pulseFactor = (sinf(GlowTime * 3.0f) + 1.0f) * 0.5f;
            ImVec4 baseCol = ThemeColor;
            ImVec4 targetCol = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
            ImVec4 finalPulseCol = ImLerp(baseCol, targetCol, pulseFactor * 0.4f);
            finalPulseCol.w = 1.0f;
            dl->AddText(GetFontBold(), logoSize, ImVec2(topLeftMin.x + S(18) + NovaW, logoY), ImGui::GetColorU32(finalPulseCol), "+");

            float mainAreaY = wp.y + topBarPad + topBarH + topBarPad;
            float sidebarY = mainAreaY;
            float sidebarH = ws.y - mainAreaY - pad + wp.y;
            float contentY = sidebarY;
            float contentH = sidebarH;

            dl->AddRectFilled(ImVec2(sidebarX, sidebarY), ImVec2(sidebarX + sidebarW, sidebarY + sidebarH), ColSidebar(), S(8.0f));
            for (int i = 0; i < TabCount; i++)
            {
                ImGui::SetCursorScreenPos(ImVec2(sidebarX + S(3), sidebarY + S(8) + i * S(36)));
                ImGui::PushID(i);
                CategoryButton(i, TabNames[i], ActiveTab == i, sidebarW - S(6), S(32), i == TabCount - 1);
                ImGui::PopID();
            }

            float panelH = (contentH - panelGap) * 0.5f;
            ImVec2 p1(contentX, contentY), p2(contentX + panelW + panelGap, contentY), p3(contentX, contentY + panelH + panelGap), p4(contentX + panelW + panelGap, contentY + panelH + panelGap);

            auto EspColor = [](const char* label, float* c)
                {
                    ImVec4 v(c[0], c[1], c[2], c[3]);
                    ColorEdit(label, &v);
                    c[0] = v.x; c[1] = v.y; c[2] = v.z; c[3] = v.w;
                };

            switch (ActiveTab)
            {
            case 0:
                BeginChildPanel("##weapon_adder", ICON_FA_PLUS, "WEAPON ADDER", p1, ImVec2(panelW, panelH));
                EndChildPanel();
                BeginChildPanel("##weapon_remover", ICON_FA_MINUS, "WEAPON REMOVER", p2, ImVec2(panelW, panelH));
                EndChildPanel();
                BeginChildPanel("##misc_tab0", ICON_FA_ELLIPSIS, "MISC", p3, ImVec2(panelW, panelH));
                EndChildPanel();
                BeginChildPanel("##adder_all", ICON_FA_CROWN, "ACCOUNT MAXING", p4, ImVec2(panelW, panelH));
                EndChildPanel();
                {
                    ImDrawList* fg = ImGui::GetForegroundDrawList();
                    ImVec2 areaMin(contentX, contentY);
                    ImVec2 areaMax(contentX + contentW, contentY + contentH);
                    fg->AddRectFilled(areaMin, areaMax, IM_COL32(0, 0, 0, (int)(150 * CurrentAlpha)), S(8.0f));

                    const char* msg = "Coming soon";
                    float msgSize = FontSize() * 1.8f;
                    ImVec2 msgSz = GetFontBold()->CalcTextSizeA(msgSize, FLT_MAX, 0.0f, msg);
                    ImVec2 msgPos(areaMin.x + ((areaMax.x - areaMin.x) - msgSz.x) * 0.5f,
                        areaMin.y + ((areaMax.y - areaMin.y) - msgSz.y) * 0.5f);
                    ImU32 txtCol = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.75f * CurrentAlpha));
                    fg->AddText(GetFontBold(), msgSize, msgPos, txtCol, msg);
                }
                break;
            case 1:
                BeginChildPanel("##gameplaymods", ICON_FA_GAMEPAD, "GAMEPLAY MODS", p1, ImVec2(panelW, panelH));
                {
                    Checkbox("Shoot Lasers", &Variables::Gameplay::m_bRailgun);
                    Checkbox("Shoot Rockets", &Variables::Gameplay::m_bBazooka);
                    Checkbox("Shoot Shotgun", &Variables::Gameplay::m_bShotgun);
                    Checkbox("Shoot Harpoon", &Variables::Gameplay::m_bHarpoon);
                    Checkbox("Exploding Bullets", &Variables::Gameplay::m_bExplodingBullets);
                    Checkbox("Godmode", &Variables::Gameplay::m_bGodmode);
                    Checkbox("Infinite Ammo", &Variables::Gameplay::m_bInfiniteAmmo);
                   // Checkbox("Super Speed", &Variables::Gameplay::m_bSuperSpeed);
                   // Slider("Speed Multiplier", &Variables::Gameplay::m_fSuperSpeedMultiplier, 1.0f, 50.0f);
                   // Checkbox("Super Jump", &Variables::Gameplay::m_bSuperJump);
                   // Slider("Jump Multiplier", &Variables::Gameplay::m_fSuperJumpMultiplier, 1.0f, 50.0f);
                   // Checkbox("Infinite Jump", &Variables::Gameplay::m_bInfiniteJump);
                   // Slider("Inf Jump Force", &Variables::Gameplay::m_fInfiniteJumpForce, 1.0f, 50.0f);
                }
                EndChildPanel();

                BeginChildPanel("##visuals", ICON_FA_EYE, "VISUALS", p2, ImVec2(panelW, panelH));
                {
                    Checkbox("Box ESP", &Variables::Visuals::m_bESP);
                    Checkbox("Lines", &Variables::Visuals::m_bLines);
                    Checkbox("Chams", &Variables::Visuals::m_bChams);
                    Checkbox("Team Check", &Variables::Visuals::m_bTeamCheck);
                   // Checkbox("Health", &Variables::Visuals::m_bHealth);
                    Checkbox("Names", &Variables::Visuals::m_bNames);
                    Checkbox("Skeleton", &Variables::Visuals::m_bSkeleton);
                    ImGui::Spacing();
                    EspColor("Box Color", Esp::Colors::m_fBox);
                    EspColor("Line Color", Esp::Colors::m_fLine);
                    EspColor("Chams Color", Esp::Colors::m_fChams);
                    EspColor("Skeleton Color", Esp::Colors::m_fSkeleton);
                }
                EndChildPanel();

                BeginChildPanel("##aim", ICON_FA_CROSSHAIRS, "AIM", p3, ImVec2(panelW, panelH));
                {
                    Checkbox("Aimbot", &Variables::Aim::m_bAimbot);
                    Checkbox("Silent Aim", &Variables::Aim::m_bSilentAim);
                    Checkbox("Triggerbot", &Variables::Aim::m_bTriggerbot);
                    Checkbox("Team Check", &Variables::Aim::m_bTeamCheck);
                    Checkbox("Visible Check", &Variables::Aim::m_bVisibleCheck);
                    Checkbox("Draw FOV Circle", &Variables::Aim::m_bDrawFov);
                    SliderInt("Aimbot FOV", &Variables::Aim::m_iFov, 10, 500);
                    EspColor("Fov Color", Esp::Colors::m_fFov);
                    SliderInt("Smoothness", &Variables::Aim::m_iSmooth, 1, 100);
                    KeyBind("Aim Key", &Variables::Aim::m_iKey);
                }
                EndChildPanel();
                break;
            case 2:
                BeginChildPanel("##playerinfo", ICON_FA_CIRCLE_INFO, "PLAYER INFO", p1, ImVec2(panelW, panelH));
                {
                    Text("Name: %s", Variables::Miscellaneous::m_sPlayerUsername.c_str());
                    Text("Level: %d", Variables::Miscellaneous::m_iPlayerLevel);
                    Text("Version: %s", Variables::Miscellaneous::m_sGameVersion.c_str());
                    Text("ID: %s", Variables::Miscellaneous::m_sPlayerID.c_str());
                }
                EndChildPanel();
                BeginChildPanel("##appearance", ICON_FA_PAINTBRUSH, "APPEARANCE", p2, ImVec2(panelW, panelH));
                {
                    ColorEdit("Theme Color", &ThemeColor);
                    ImGui::Spacing();
                    Combo("Theme", &CurrentThemeIndex, ThemeNames, 45);
                    ImGui::Spacing();
                    ImGui::GetWindowDrawList()->AddText(GetFont(), FontSize(), ImGui::GetCursorScreenPos(), ColText(), "Menu Scale");
                    ImGui::Dummy(ImVec2(0, FontSize()));
                    Combo("Scale", &DPIIndex, DPILabels, 6);
                }
                EndChildPanel();
                break;
            case 3:
                BeginChildPanel("##about", ICON_FA_CIRCLE_QUESTION, "ABOUT", p1, ImVec2(panelW, panelH));
                {
                    Text("Kees Menu v1.3");
                    ImGui::Spacing();
                }
                EndChildPanel();
                BeginChildPanel("##userinfo", ICON_FA_INFO, "USER INFO", p2, ImVec2(panelW, panelH));
                {
                    Text("Username: Kees");
                    Text("Subscription: Lifetime");
                    Text("Expiry: 6/06/2048");
                }
                EndChildPanel();
                BeginChildPanel("##credits", ICON_FA_BOOK, "CREDITS", p3, ImVec2(panelW, panelH));
                {
                    Text("Skidded by Kees");

                    TextDim("Special thanks to Leminare");
                    TextDim("for open-sourcing Nova");
                }
                EndChildPanel();
                break;
            }
            ImGui::End();
        }
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(4);
    }

    Esp::Draw();
    ReleaseStaleTrigger();

    if (Variables::Aim::m_bDrawFov && (Variables::Aim::m_bAimbot || Variables::Aim::m_bSilentAim))
    {
        ImVec2 disp = ImGui::GetIO().DisplaySize;
        ImVec2 center(disp.x * 0.5f, disp.y * 0.5f);
        float radius = (float)Variables::Aim::m_iFov;
        ImDrawList* fovDl = ImGui::GetBackgroundDrawList();
        const float* fc = Esp::Colors::m_fFov;
        fovDl->AddCircle(center, radius, ImGui::ColorConvertFloat4ToU32(ImVec4(fc[0], fc[1], fc[2], fc[3])), 128, 1.5f);
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(18.f / 255.f, 18.f / 255.f, 22.f / 255.f, 0.94f));
    ImGui::RenderNotifications();
    ImGui::PopStyleVar(1);
    ImGui::PopStyleColor(1);

    ImGui::EndFrame();
    ImGui::Render();
    context->OMSetRenderTargets(1, &targetview, nullptr);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
}