module miku_showcase;

import std;
import gui;
import hid;
import math;

namespace hitagi::examples::miku {

void MikuShowcase::BuildUi() {
    using gui::Length;
    const auto full = Length::Grow();

    // Pro NLE neutral obsidian/graphite palette (CapCut / DaVinci Resolve / Final Cut Pro inspired)
    const math::Color bg_canvas{0.039f, 0.039f, 0.047f, 1.0f};      // #0A0A0C timeline bed & pane seam
    const math::Color bg_chrome{0.067f, 0.067f, 0.080f, 1.0f};      // #111114 top header & transport bar
    const math::Color bg_panel{0.078f, 0.078f, 0.094f, 1.0f};       // #141418 right inspector & mobile sheet
    const math::Color bg_recessed{0.048f, 0.048f, 0.059f, 1.0f};    // #0C0C0F recessed pill tracks & inputs
    const math::Color bg_surface{0.118f, 0.118f, 0.141f, 1.0f};     // #1E1E24 elevated borderless buttons
    const math::Color bg_seg_active{0.184f, 0.188f, 0.224f, 1.0f};  // #2F3039 active segmented pill
    const math::Color hairline{1.0f, 1.0f, 1.0f, 0.065f};           // ultra-subtle divider

    const math::Color accent{0.133f, 0.827f, 0.773f, 1.0f};         // #22D3C5 Miku mint
    const math::Color accent_soft{0.133f, 0.827f, 0.773f, 0.16f};
    const math::Color accent_text{0.76f, 0.99f, 0.96f, 1.0f};
    const math::Color accent_solid_txt{0.035f, 0.090f, 0.095f, 1.0f};

    const math::Color rose{0.957f, 0.247f, 0.369f, 1.0f};           // #F43F5E CapCut rose CTA & trim handles
    const math::Color rose_soft{0.957f, 0.247f, 0.369f, 0.18f};
    const math::Color rose_text{1.00f, 0.86f, 0.89f, 1.0f};
    const math::Color amber{0.960f, 0.650f, 0.140f, 1.0f};          // #F5A624 Hold-to-Reference (Original Guide Voice)
    const math::Color amber_soft{0.960f, 0.650f, 0.140f, 0.18f};
    const math::Color amber_text{1.00f, 0.90f, 0.72f, 1.0f};

    const math::Color wave_col{0.320f, 0.820f, 0.960f, 1.0f};
    const math::Color soft_col{0.680f, 0.580f, 0.980f, 1.0f};
    const math::Color solid_col{0.980f, 0.570f, 0.240f, 1.0f};
    const math::Color bri_col{0.820f, 0.840f, 0.880f, 1.0f};

    const math::Color text_hi{0.957f, 0.957f, 0.969f, 1.0f};        // #F4F4F7
    const math::Color text_mid{0.690f, 0.698f, 0.745f, 1.0f};       // #B0B2BE
    const math::Color text_dim{0.445f, 0.455f, 0.510f, 1.0f};       // #717482
    const math::Color soft_shadow{0.0f, 0.0f, 0.0f, 0.36f};

    const auto win_w  = m_App.GetWindowWidth();
    const auto win_h  = m_App.GetWindowHeight();
    const bool mobile =
#if defined(__ANDROID__)
        true;
#else
        (win_w > 0 && win_h > 0 && win_w < win_h);
#endif
    const float raw_ime_dp   = static_cast<float>(m_App.GetSoftKeyboardHeightPx()) / std::max(1.0f, m_App.GetDpiRatio());
    const bool  pointer_down = m_App.GetInputState().GetBool(hid::VirtualKeyCode::MOUSE_L_BUTTON);
    // While a finger is pressed (e.g. tapping Send as the keyboard starts hiding), freeze the lift
    // so the button never slides out from under the finger before ACTION_UP completes the click.
    if (!pointer_down || raw_ime_dp >= m_ImeLiftDp) {
        m_ImeLiftDp = raw_ime_dp;
    }
    const bool ime_open = mobile && (m_ImeLiftDp > 40.0f);

    const float font_xs = 9.5f;
    const float font_sm = 10.5f;
    const float font_md = 11.5f;
    const float font_lg = 13.0f;

    // ── Reusable NLE Primitive Styles (Zero Border Soup!) ────────────────
    const auto seg_track_box = gui::BoxStyle{
        .bg            = bg_recessed,
        .border_color  = hairline,
        .border_width  = 1.0f,
        .corner_radius = {8, 8, 8, 8},
    };

    const auto make_seg_btn = [&](bool active, bool grow = false, float h = 24.0f, math::Color active_bg = {}) -> gui::UiOptions {
        const bool custom_bg = active_bg.a > 0.01f;
        return gui::UiOptions{
            .layout       = {.width = grow ? full : Length::Fit(), .height = Length::Px(h)},
            .box          = {.bg            = active ? (custom_bg ? active_bg : bg_seg_active) : math::Color{0, 0, 0, 0},
                             .corner_radius = {6, 6, 6, 6},
                             .shadow_color  = active ? soft_shadow : math::Color{},
                             .shadow_blur   = active ? 4.0f : 0.0f,
                             .shadow_offset = {0.0f, 1.0f}},
            .text         = {.font_size = mobile ? font_sm : font_md,
                             .color     = active ? text_hi : text_mid,
                             .align     = gui::Align::Center},
            .text_padding = {mobile ? 7.0f : 10.0f, 3.0f},
        };
    };

    const auto make_ghost_btn = [&](bool active = false, bool grow = false, float h = 26.0f) -> gui::UiOptions {
        return gui::UiOptions{
            .layout       = {.width = grow ? full : Length::Fit(), .height = Length::Px(h)},
            .box          = {.bg            = active ? accent_soft : bg_surface,
                             .corner_radius = {7, 7, 7, 7}},
            .text         = {.font_size = mobile ? font_sm : font_md,
                             .color     = active ? accent_text : text_mid,
                             .align     = gui::Align::Center},
            .text_padding = {mobile ? 7.0f : 10.0f, 3.0f},
        };
    };

    const auto make_rose_soft_btn = [&](bool grow = false, float h = 26.0f) -> gui::UiOptions {
        return gui::UiOptions{
            .layout       = {.width = grow ? full : Length::Fit(), .height = Length::Px(h)},
            .box          = {.bg = rose_soft, .corner_radius = {7, 7, 7, 7}},
            .text         = {.font_size = mobile ? font_sm : font_md, .color = rose_text, .align = gui::Align::Center},
            .text_padding = {mobile ? 7.0f : 10.0f, 3.0f},
        };
    };

    const auto make_solid_cta = [&](math::Color bg, math::Color fg, bool grow = false, float h = 26.0f) -> gui::UiOptions {
        return gui::UiOptions{
            .layout       = {.width = grow ? full : Length::Fit(), .height = Length::Px(h)},
            .box          = {.bg            = bg,
                             .corner_radius = {7, 7, 7, 7},
                             .shadow_color  = {bg.r, bg.g, bg.b, 0.28f},
                             .shadow_blur   = 6.0f,
                             .shadow_offset = {0.0f, 1.5f}},
            .text         = {.font_size = mobile ? font_sm : font_md, .color = fg, .align = gui::Align::Center},
            .text_padding = {mobile ? 10.0f : 12.0f, 3.0f},
        };
    };

    const auto format_tc = [](double sec) -> std::string {
        const double s = std::max(0.0, sec);
        const int    m = static_cast<int>(s) / 60;
        const double r = s - static_cast<double>(m * 60);
        return std::format("{:02d}:{:05.2f}", m, r);
    };

    const auto prev_controls = m_Controls;
    const auto& input        = m_App.GetInputState();
    const auto  mouse        = math::vec2f{input.GetFloat(hid::MouseEvent::MOVE_X), input.GetFloat(hid::MouseEvent::MOVE_Y)};
    const bool  mouse_down   = input.GetBool(hid::VirtualKeyCode::MOUSE_L_BUTTON);
    const bool  mouse_new    = input.GetBoolNew(hid::VirtualKeyCode::MOUSE_L_BUTTON);

    // Resolve continuous multi-clip timeline state (or single-clip E2E override)
    TimelineState tl;
    if (m_AcousticOverride) {
        const double ov_dur = std::max(0.0, m_AcousticOverride->duration_ms * 0.001);
        tl.revision         = m_AcousticOverrideRev + 1;
        tl.total_sec        = ov_dur;
        tl.playhead_sec     = (m_AcousticOverridePlayhead >= 0.0f) ? (static_cast<double>(m_AcousticOverridePlayhead) * ov_dur) : -1.0;
        tl.clips.push_back(TimelineClip{
            .clip_id   = 1,
            .start_sec = 0.0,
            .end_sec   = ov_dur,
            .snapshot  = m_AcousticOverride,
            .take_id   = m_AcousticOverride->take_id,
            .ja_text   = m_AcousticOverride->text,
            .voicebank = m_AcousticOverride->voicebank_name,
        });
    } else if (m_CsClient.IsEnabled()) {
        tl = m_CsClient.TimelineSnapshot();
    }
#if !defined(__ANDROID__)
    else if (m_Tts) {
        tl = m_Tts->TimelineSnapshot();
    }
#endif

    const bool   is_playing = tl.is_playing;
    const bool   is_paused  = tl.is_paused;
    const double dur_sec    = tl.total_sec;
    const double cur_sec    = (tl.playhead_sec >= 0.0) ? tl.playhead_sec : 0.0;

    // Pick active clip snapshot under playhead (or latest clip) for header telemetry
    std::shared_ptr<const AcousticSnapshot> snap;
    for (const auto& c : tl.clips) {
        if (c.snapshot && tl.playhead_sec >= c.start_sec && tl.playhead_sec <= c.end_sec + 0.05) {
            snap = c.snapshot;
            break;
        }
    }
    if (!snap && !tl.clips.empty()) {
        snap = tl.clips.back().snapshot;
    }

    if (tl.clips.empty()) {
        m_SelStartSec       = -1.0;
        m_SelEndSec         = -1.0;
        m_SelDragMode       = RangeDragMode::None;
        m_TimelineScrollSec = 0.0f;
    } else if (m_SelStartSec >= 0.0 && m_SelEndSec > m_SelStartSec) {
        m_SelStartSec = std::clamp(m_SelStartSec, 0.0, dur_sec);
        m_SelEndSec   = std::clamp(m_SelEndSec, m_SelStartSec, dur_sec);
    }

    const float default_px_per_sec = mobile ? 190.0f : 260.0f;
    if (m_TimelinePxPerSec < 10.0f) m_TimelinePxPerSec = default_px_per_sec;
    constexpr float kTimelinePadL = 8.0f;

    // ── Pull-Up / Pull-Down Acoustic Area Height Splitter (Mobile & Desktop) ──
    const float dpi_safe         = std::max(1.0f, m_App.GetDpiRatio());
    const float logical_win_h    = (win_h > 0) ? (static_cast<float>(win_h) / dpi_safe) : (mobile ? 880.0f : 720.0f);
    const float default_tl_h     = mobile ? 156.0f : 256.0f;
    const float min_tl_h         = mobile ? 120.0f : 168.0f;
    const float max_tl_h         = std::max(min_tl_h + 60.0f, logical_win_h - (mobile ? 260.0f : 210.0f));
    const float expanded_tl_h    = std::clamp(logical_win_h * (mobile ? 0.54f : 0.56f), min_tl_h + 80.0f, max_tl_h);
    if (m_TimelineCanvasHeight < 10.0f) m_TimelineCanvasHeight = default_tl_h;
    m_TimelineCanvasHeight = std::clamp(m_TimelineCanvasHeight, min_tl_h, max_tl_h);

    if (const auto sp_it = prev_controls.find("timeline_splitter"); sp_it != prev_controls.end()) {
        const auto  sp_disp = m_Gui.DisplayRect(sp_it->second.rect);
        const float top_pad = (mobile ? 14.0f : 4.0f) * dpi_safe;
        const float bot_pad = 2.0f * dpi_safe;
        const bool  in_sp   = (mouse.x >= sp_disp.x && mouse.x <= sp_disp.x + sp_disp.z &&
                               mouse.y >= sp_disp.y - top_pad && mouse.y <= sp_disp.y + sp_disp.w + bot_pad);
        if (in_sp && mouse_new) {
            m_DraggingTimelineHeight = true;
            m_TimelineHeightDragged  = false;
            m_HeightDragStartY       = mouse.y / dpi_safe;
            m_HeightDragStartH       = m_TimelineCanvasHeight;
        }
    }
    if (m_DraggingTimelineHeight) {
        if (mouse_down) {
            const float dy = (mouse.y / dpi_safe) - m_HeightDragStartY;
            if (std::abs(dy) >= 5.0f) m_TimelineHeightDragged = true;
            m_TimelineCanvasHeight = std::clamp(m_HeightDragStartH - dy, min_tl_h, max_tl_h);
        } else {
            // Quick tap on splitter pill without dragging toggles compact <-> expanded!
            if (!m_TimelineHeightDragged) {
                const bool is_expanded = (m_TimelineCanvasHeight > (default_tl_h + expanded_tl_h) * 0.5f);
                m_TimelineCanvasHeight = is_expanded ? default_tl_h : expanded_tl_h;
            }
            m_DraggingTimelineHeight = false;
            m_TimelineHeightDragged  = false;
        }
    }

    const auto compute_view_limits = [&](float pps, float view_w) {
        struct ViewLimits {
            float view_span_s    = 1.0f;
            float content_span_s = 3.0f;
            float max_scroll     = 0.0f;
        };
        ViewLimits vl;
        vl.view_span_s    = std::max(0.15f, (std::max(40.0f, view_w) - kTimelinePadL) / std::max(1.0f, pps));
        vl.content_span_s = std::max(3.0f, static_cast<float>(std::max(dur_sec, cur_sec)) + 1.50f);
        vl.max_scroll     = std::max(0.0f, vl.content_span_s - vl.view_span_s);
        return vl;
    };

    // ── CapCut / NLE Continuous Timeline: True Time-Scale Zoom, Single-Finger Pan & Mark Mode ──
    m_AcousticHoverSec     = -1.0;
    const float zoom_delta = input.GetFloatDelta(hid::MouseEvent::SCROLL_X) + input.GetFloatDelta(hid::MouseEvent::SCROLL_Y);
    bool        zoomed_now = false;
    if (const auto found = prev_controls.find("acoustic_canvas"); found != prev_controls.end()) {
        const float cw   = found->second.rect.z;
        const auto  disp = m_Gui.DisplayRect(found->second.rect);
        if (cw > 20.0f && disp.z > 20.0f) {
            const float local_x = (mouse.x - disp.x) * (cw / disp.z);
            const bool  in_box  = m_Gui.PointerIn(found->second.rect);
            auto        vl      = compute_view_limits(m_TimelinePxPerSec, cw);

            // 1. Two-finger pinch (Android) / mouse-wheel (Desktop) true time-scale zoom anchored at pointer/midpoint
            if (in_box && std::abs(zoom_delta) > 1e-4f) {
                zoomed_now = true;
                if (m_SelDragMode == RangeDragMode::New || m_SelDragMode == RangeDragMode::LeftHandle ||
                    m_SelDragMode == RangeDragMode::RightHandle || m_SelDragMode == RangeDragMode::Move) {
                    m_SelStartSec = m_SelDragStartS;
                    m_SelEndSec   = m_SelDragStartE;
                }
                m_SelDragMode = RangeDragMode::None;

                const float t_anchor = m_TimelineScrollSec + (local_x - kTimelinePadL) / m_TimelinePxPerSec;
                const float factor   = std::exp(std::clamp(zoom_delta, -4.0f, 4.0f) * 0.28f);
                m_TimelinePxPerSec   = std::clamp(m_TimelinePxPerSec * factor, 60.0f, 3200.0f);
                vl                   = compute_view_limits(m_TimelinePxPerSec, cw);
                m_TimelineScrollSec  = std::clamp(t_anchor - (local_x - kTimelinePadL) / m_TimelinePxPerSec, 0.0f, vl.max_scroll);
            } else {
                m_TimelineScrollSec = std::clamp(m_TimelineScrollSec, 0.0f, vl.max_scroll);
            }

            const double t_mouse = std::max(0.0, static_cast<double>(m_TimelineScrollSec) + static_cast<double>(local_x - kTimelinePadL) / static_cast<double>(m_TimelinePxPerSec));
            const double t_clamp = std::clamp(t_mouse, 0.0, dur_sec);
            if (in_box && dur_sec > 0.01 && t_mouse <= dur_sec) {
                m_AcousticHoverSec = t_mouse;
            }

            // 2. Single-finger interaction:
            //    - Default (Browse/Pan mode, !m_MarkMode): drag left/right pans the continuous multi-sentence timeline;
            //      grabbing an existing range's left/right rose handle still trims it directly.
            //    - Mark mode (m_MarkMode == true): swipe left/right selects / moves / trims the [start, end] range.
            if (!zoomed_now && !m_DraggingTimelineHeight) {
                const bool  has_existing = (dur_sec > 0.01 && m_SelStartSec >= 0.0 && m_SelEndSec > m_SelStartSec + 0.01);
                const float sx0_local    = has_existing ? (kTimelinePadL + (static_cast<float>(m_SelStartSec) - m_TimelineScrollSec) * m_TimelinePxPerSec) : -1e6f;
                const float sx1_local    = has_existing ? (kTimelinePadL + (static_cast<float>(m_SelEndSec) - m_TimelineScrollSec) * m_TimelinePxPerSec) : -1e6f;
                const float handle_px    = mobile ? 20.0f : 14.0f;

                if (in_box && mouse_new) {
                    StopScript(false);
                    m_SelAnchorSec      = t_clamp;
                    m_SelDragStartS     = m_SelStartSec;
                    m_SelDragStartE     = m_SelEndSec;
                    m_PanStartMouseX    = local_x;
                    m_PanStartScrollSec = m_TimelineScrollSec;

                    if (has_existing && std::abs(local_x - sx0_local) <= handle_px) {
                        m_SelDragMode = RangeDragMode::LeftHandle;
                    } else if (has_existing && std::abs(local_x - sx1_local) <= handle_px) {
                        m_SelDragMode = RangeDragMode::RightHandle;
                    } else if (m_MarkMode && dur_sec > 0.01) {
                        if (has_existing && local_x > sx0_local && local_x < sx1_local) {
                            m_SelDragMode = RangeDragMode::Move;
                        } else {
                            m_SelDragMode = RangeDragMode::New;
                        }
                    } else {
                        m_SelDragMode = RangeDragMode::Pan;
                    }
                } else if (m_SelDragMode != RangeDragMode::None && mouse_down) {
                    constexpr double kMinSpanSec = 0.025;
                    switch (m_SelDragMode) {
                        case RangeDragMode::Pan: {
                            const float dx_logical = local_x - m_PanStartMouseX;
                            m_TimelineScrollSec    = std::clamp(m_PanStartScrollSec - dx_logical / m_TimelinePxPerSec, 0.0f, vl.max_scroll);
                            break;
                        }
                        case RangeDragMode::LeftHandle:
                            m_SelStartSec = std::clamp(t_clamp, 0.0, m_SelEndSec - kMinSpanSec);
                            break;
                        case RangeDragMode::RightHandle:
                            m_SelEndSec = std::clamp(t_clamp, m_SelStartSec + kMinSpanSec, dur_sec);
                            break;
                        case RangeDragMode::Move: {
                            const double span  = m_SelDragStartE - m_SelDragStartS;
                            const double delta = t_clamp - m_SelAnchorSec;
                            const double ns    = std::clamp(m_SelDragStartS + delta, 0.0, std::max(0.0, dur_sec - span));
                            m_SelStartSec      = ns;
                            m_SelEndSec        = ns + span;
                            break;
                        }
                        case RangeDragMode::New:
                            if (std::abs(local_x - m_PanStartMouseX) > 6.0f && std::abs(t_clamp - m_SelAnchorSec) > 0.015) {
                                m_SelStartSec = std::min(m_SelAnchorSec, t_clamp);
                                m_SelEndSec   = std::max(m_SelAnchorSec, t_clamp);
                            }
                            break;
                        default: break;
                    }
                } else if (!mouse_down) {
                    m_SelDragMode = RangeDragMode::None;
                }
            }

            // 3. Constant-velocity CapCut auto-follow across all concatenated sentences during live playback
            if (is_playing && m_SelDragMode == RangeDragMode::None && !zoomed_now && tl.playhead_sec >= 0.0) {
                const float target_scroll = static_cast<float>(tl.playhead_sec) - 0.55f * vl.view_span_s;
                m_TimelineScrollSec       = std::clamp(target_scroll, 0.0f, vl.max_scroll);
            }
        }
    }
    if (!mouse_down) m_SelDragMode = RangeDragMode::None;

    const bool   has_range = dur_sec > 0.01 && m_SelStartSec >= 0.0 && m_SelEndSec > m_SelStartSec + 0.01;
    const double sel_s_sec = has_range ? m_SelStartSec : 0.0;
    const double sel_e_sec = has_range ? m_SelEndSec : 0.0;
    const float  zoom_mult = m_TimelinePxPerSec / default_px_per_sec;

    const auto hover_info = AcousticCanvasRenderer::SampleHover(tl.clips, m_AcousticHoverSec);

    const auto do_toggle_mark_mode = [&] {
        StopScript(false);
        m_MarkMode = !m_MarkMode;
    };
    const auto do_set_in = [&] {
        if (dur_sec <= 0.01) return;
        StopScript(false);
        const double p = (tl.playhead_sec >= 0.0) ? tl.playhead_sec : (m_AcousticHoverSec >= 0.0 ? m_AcousticHoverSec : (dur_sec * 0.25));
        m_SelStartSec  = std::clamp(p, 0.0, std::max(0.0, dur_sec - 0.03));
        if (m_SelEndSec <= m_SelStartSec + 0.02) {
            m_SelEndSec = std::clamp(m_SelStartSec + 0.32, m_SelStartSec + 0.03, dur_sec);
        }
    };
    const auto do_set_out = [&] {
        if (dur_sec <= 0.01) return;
        StopScript(false);
        const double p = (tl.playhead_sec >= 0.0) ? tl.playhead_sec : (m_AcousticHoverSec >= 0.0 ? m_AcousticHoverSec : (dur_sec * 0.65));
        m_SelEndSec    = std::clamp(p, 0.03, dur_sec);
        if (m_SelStartSec < 0.0 || m_SelStartSec >= m_SelEndSec - 0.02) {
            m_SelStartSec = std::clamp(m_SelEndSec - 0.35, 0.0, std::max(0.0, m_SelEndSec - 0.03));
        }
    };
    const auto do_play_pause = [&] {
        if (dur_sec <= 0.01) return;
        StopScript(false);
        if (is_playing) {
            if (m_CsClient.IsEnabled()) m_CsClient.PausePlayback();
#if !defined(__ANDROID__)
            else if (m_Tts) m_Tts->PausePlayback();
#endif
            return;
        }
        const double s = has_range ? sel_s_sec : 0.0;
        const double e = has_range ? sel_e_sec : 0.0;
        if (m_CsClient.IsEnabled()) m_CsClient.ResumeOrPlay(s, e);
#if !defined(__ANDROID__)
        else if (m_Tts) m_Tts->ResumeOrPlay(s, e);
#endif
    };

    // ── Hold-to-Reference A/B Button ("原声"): Press & Hold = Original Guide Voice, Release = Miku Voice ──
    bool hold_ref_now = m_HoldRefActive;
    if (const auto it = prev_controls.find("mk_hold_ref"); it != prev_controls.end()) {
        if (mouse_new && m_Gui.PointerIn(it->second.rect)) {
            hold_ref_now = true;
        }
    }
    if (!mouse_down) {
        hold_ref_now = false;
    }
    const bool prev_hold_ref = m_HoldRefActive;
    m_HoldRefActive          = hold_ref_now;
    if (m_CsClient.IsEnabled()) m_CsClient.SetReferenceMonitor(m_HoldRefActive);
#if !defined(__ANDROID__)
    else if (m_Tts) m_Tts->SetReferenceMonitor(m_HoldRefActive);
#endif
    if (m_HoldRefActive && !prev_hold_ref && !is_playing && dur_sec > 0.01) {
        // Pressing & holding "原声" while stopped/paused immediately plays the selection (or current/latest audio) in Original voice!
        StopScript(false);
        const double s = has_range ? sel_s_sec : 0.0;
        const double e = has_range ? sel_e_sec : 0.0;
        if (m_CsClient.IsEnabled()) m_CsClient.ResumeOrPlay(s, e);
#if !defined(__ANDROID__)
        else if (m_Tts) m_Tts->ResumeOrPlay(s, e);
#endif
    }
    const auto ref_btn_label = [&]() -> const char* {
        return m_HoldRefActive ? "● 原声" : "原声";
    };
    const auto ref_btn_style = [&](float h) -> gui::UiOptions {
        if (m_HoldRefActive) return make_solid_cta(amber, accent_solid_txt, false, h);
        return gui::UiOptions{
            .layout       = {.width = Length::Fit(), .height = Length::Px(h)},
            .box          = {.bg = amber_soft, .corner_radius = {7, 7, 7, 7}},
            .text         = {.font_size = mobile ? font_sm : font_md, .color = amber_text, .align = gui::Align::Center},
            .text_padding = {mobile ? 7.0f : 10.0f, 3.0f},
        };
    };
    const auto play_btn_label = [&]() -> const char* {
        if (is_playing) return "|| Pause";
        if (is_paused) return "▶ Resume";
        if (has_range) return "▶ Loop Sel";
        return "▶ Play";
    };
    const auto play_btn_style = [&](float h) -> gui::UiOptions {
        if (is_playing) return make_solid_cta(accent, accent_solid_txt, false, h);
        if (is_paused || has_range) return make_solid_cta(text_hi, bg_canvas, false, h);
        return make_ghost_btn(false, false, h);
    };
    const auto mark_btn_label = [&]() -> const char* {
        return m_MarkMode ? "● Mark ON" : "● Mark";
    };
    const auto mark_btn_style = [&](float h) -> gui::UiOptions {
        return m_MarkMode ? make_solid_cta(rose, text_hi, false, h) : make_rose_soft_btn(false, h);
    };
    const auto do_send_report = [&] {
        if (!has_range || tl.clips.empty()) return;
        // Resolve which clip in the continuous timeline owns the marked selection midpoint
        const double        mid_sec     = 0.5 * (sel_s_sec + sel_e_sec);
        const TimelineClip* target_clip = &tl.clips.back();
        double              best_dist   = 1e9;
        for (const auto& c : tl.clips) {
            if (mid_sec >= c.start_sec && mid_sec <= c.end_sec) {
                target_clip = &c;
                break;
            }
            const double d = std::min(std::abs(mid_sec - c.start_sec), std::abs(mid_sec - c.end_sec));
            if (d < best_dist) {
                best_dist   = d;
                target_clip = &c;
            }
        }
        const auto*  target_snap = target_clip->snapshot.get();
        const double clip_dur    = std::max(0.01, target_clip->end_sec - target_clip->start_sec);
        const double local_s     = std::clamp(sel_s_sec - target_clip->start_sec, 0.0, clip_dur);
        const double local_e     = std::clamp(sel_e_sec - target_clip->start_sec, local_s + 0.01, clip_dur);

        AcousticIssueReport rep;
        rep.take_id = !target_clip->take_id.empty() ? target_clip->take_id : (target_snap ? target_snap->take_id : std::string{});
#if defined(__ANDROID__)
        rep.client_platform = "android";
#else
        rep.client_platform = mobile ? "mobile" : "desktop";
#endif
        rep.backend        = !target_clip->backend.empty() ? target_clip->backend : (target_snap ? std::string(SynthBackendName(target_snap->backend)) : "neural");
        rep.style          = target_clip->style;
        rep.voicebank      = !target_clip->voicebank.empty() ? target_clip->voicebank : (target_snap ? target_snap->voicebank_name : std::string{});
        rep.xsy_enabled    = target_snap ? target_snap->xsy_enabled : true;
        rep.ja_text        = !target_clip->ja_text.empty() ? target_clip->ja_text : (target_snap ? target_snap->text : std::string(m_Facial.CurrentSubtitle()));
        rep.zh_text        = !target_clip->zh_text.empty() ? target_clip->zh_text : m_SubtitleZh;
        rep.duration_ms    = clip_dur * 1000.0;
        rep.range_start_ms = local_s * 1000.0;
        rep.range_end_ms   = local_e * 1000.0;
        rep.tag            = m_IssueTag;
        rep.note           = m_IssueNote;

        if (m_CsClient.IsEnabled()) {
            const auto meta = m_CsClient.LatestTakeMeta();
            if (rep.take_id.empty()) rep.take_id = meta.take_id;
            if (rep.ja_text.empty()) rep.ja_text = meta.ja_text;
            if (rep.zh_text.empty()) rep.zh_text = meta.zh_text;
            if (rep.style.empty()) rep.style = meta.style;
            m_CsClient.SendIssueReportAsync(std::move(rep));
            m_LocalFeedback.clear();
        }
#if !defined(__ANDROID__)
        else if (m_Tts) {
            const auto take = m_Tts->LatestTakeSnapshot();
            if (rep.ja_text.empty()) rep.ja_text = take.ja_text;
            if (rep.zh_text.empty()) rep.zh_text = take.zh_text;
            if (rep.style.empty()) rep.style = take.style;
            if (rep.voicebank.empty()) rep.voicebank = take.voicebank;
            const auto saved = SaveDiagnosticIssueReport(rep, take.pcm, take.sample_rate, target_snap);
            if (saved.ok) {
                m_LocalFeedback = saved.phonemes_summary.empty()
                                      ? std::format("Saved {}", saved.report_id)
                                      : std::format("Saved {} [{}]", saved.report_id, saved.phonemes_summary);
            } else {
                m_LocalFeedback = "Save failed: " + saved.error;
            }
        }
#endif
    };

    const std::string status_msg = !m_LocalFeedback.empty()
                                       ? m_LocalFeedback
                                       : (m_CsClient.IsEnabled() ? m_CsClient.ReportStatusText() : std::string{});

    // ── Begin UI Tree ────────────────────────────────────────────────────
    m_Gui.BeginFrame();
    m_Gui.BeginColumn({.width = full, .height = full, .gap = 1}, {.bg = bg_canvas});

#if defined(__ANDROID__)
    m_Gui.BeginRow({.width = full, .height = Length::Px(32.0f)}, {.bg = bg_chrome});
    m_Gui.End();
#endif

    // ── Top NLE Studio Header Bar ────────────────────────────────────────
    m_Gui.BeginRow(
        {.width = full, .height = Length::Px(mobile ? 44.0f : 42.0f),
         .padding = {.left = 12, .right = 12}, .gap = 8,
         .align = gui::Align::Center, .justify = gui::Justify::SpaceBetween},
        {.bg = bg_chrome});
    {
        // Left: Minimalist Brand Identity
        m_Gui.BeginRow({.gap = 7, .align = gui::Align::Center});
        m_Gui.BeginRow({.width = Length::Px(8.0f), .height = Length::Px(8.0f)}, {.bg = accent, .corner_radius = {4, 4, 4, 4}});
        m_Gui.End();
        m_Gui.Label(mobile ? "Miku" : "MIKU STUDIO", {.font_size = mobile ? font_lg : 12.5f, .color = text_hi});
        if (!mobile) {
            const auto be     = snap ? snap->backend : SynthBackend::Neural;
            const auto pill   = (be == SynthBackend::Neural) ? "Neural · GPU" : ((be == SynthBackend::Vsynth) ? "VSynth · GPU" : "WORLD");
            const bool is_gpu = (be == SynthBackend::Neural || be == SynthBackend::Vsynth);
            m_Gui.BeginRow({.height = Length::Px(20.0f), .padding = {.left = 7, .right = 7}, .align = gui::Align::Center},
                           {.bg = bg_recessed, .corner_radius = {10, 10, 10, 10}});
            m_Gui.Label(pill, {.font_size = font_xs, .color = is_gpu ? accent : text_mid});
            m_Gui.End();
        }
        m_Gui.End();

        // Center: Sleek Recessed Segmented Camera Pill (CapCut / FCP signature!)
        m_Gui.BeginRow({.padding = {.left = 3, .top = 3, .right = 3, .bottom = 3}, .gap = 2, .align = gui::Align::Center}, seg_track_box);
        if (m_Gui.Button("cam_closeup", mobile ? "Face" : "Close-Up", make_seg_btn(m_CameraPreset == CameraPreset::CloseUp, false, 24.0f)))
            SetCameraPreset(CameraPreset::CloseUp);
        if (m_Gui.Button("cam_bust", "Bust", make_seg_btn(m_CameraPreset == CameraPreset::Bust, false, 24.0f)))
            SetCameraPreset(CameraPreset::Bust);
        if (m_Gui.Button("cam_full", "Full", make_seg_btn(m_CameraPreset == CameraPreset::FullBody, false, 24.0f)))
            SetCameraPreset(CameraPreset::FullBody);
        m_Gui.End();

        // Right: Clean Borderless Utility Controls
        m_Gui.BeginRow({.gap = 6, .align = gui::Align::Center});
        if (mobile) {
            if (m_Gui.Button("drawer_toggle", m_DrawerOpen ? "Done" : "Panel", make_ghost_btn(m_DrawerOpen, false, 28.0f)))
                m_DrawerOpen = !m_DrawerOpen;
        } else {
            if (m_Gui.Button("script_toggle", IsScriptActive() ? "Pause" : "Script", make_ghost_btn(IsScriptActive(), false, 26.0f))) {
                if (IsScriptActive()) StopScript(true);
                else StartScript();
            }
            if (m_Gui.Button("blink_now", "Blink", make_ghost_btn(false, false, 26.0f)))
                m_Facial.TriggerBlink();
            if (m_Gui.Button("toggle_physics", "Physics", make_ghost_btn(m_PhysicsEnabled, false, 26.0f)))
                SetPhysicsEnabled(!m_PhysicsEnabled);
            if (m_Gui.Button("toggle_look", "LookAt", make_ghost_btn(m_Facial.LookEnabled(), false, 26.0f)))
                m_Facial.SetLookEnabled(!m_Facial.LookEnabled());
            if (m_Gui.Button("toggle_acoustics", "Timeline", make_ghost_btn(m_ShowAcoustics, false, 26.0f)))
                m_ShowAcoustics = !m_ShowAcoustics;
            if (!m_Deterministic)
                m_Gui.Label(std::format("{:.0f}", m_Fps), {.font_size = font_sm, .color = text_dim});
        }
        m_Gui.End();
    }
    m_Gui.End();

    // ── Cinema 3D Preview Stage + Borderless Translucent Subtitle ────────
    const auto draw_viewport = [&] {
        m_Gui.BeginOverlay({.width = full, .height = full});
        m_Gui.Viewport("viewport", {}, {.layout = {.width = full, .height = full}, .box = {}});

        if (!m_Facial.CurrentSubtitle().empty()) {
            // Punctuation-aware UTF-8 wrap (never strands '!', '！', '。', '？' alone on a trailing line)
            const auto wrap_utf8 = [](std::string_view sv, std::size_t max_chars) -> std::vector<std::string> {
                const auto is_punct = [](std::string_view ch) -> bool {
                    return ch == "!" || ch == "?" || ch == "." || ch == "," ||
                           ch == "！" || ch == "？" || ch == "。" || ch == "、" || ch == "，";
                };
                std::vector<std::string> lines;
                std::size_t              pos = 0;
                while (pos < sv.size()) {
                    std::size_t cur = pos, count = 0;
                    while (cur < sv.size() && count < max_chars) {
                        const unsigned char c    = static_cast<unsigned char>(sv[cur]);
                        const std::size_t   step = (c < 0x80) ? 1 : ((c & 0xE0) == 0xC0 ? 2 : ((c & 0xF0) == 0xE0 ? 3 : 4));
                        cur                      = std::min(sv.size(), cur + step);
                        ++count;
                    }
                    // Absorb 1-2 trailing punctuation chars so they never wrap into an orphan line
                    for (int k = 0; k < 2 && cur < sv.size(); ++k) {
                        const unsigned char c    = static_cast<unsigned char>(sv[cur]);
                        const std::size_t   step = (c < 0x80) ? 1 : ((c & 0xE0) == 0xC0 ? 2 : ((c & 0xF0) == 0xE0 ? 3 : 4));
                        if (cur + step <= sv.size() && is_punct(sv.substr(cur, step))) cur += step;
                        else break;
                    }
                    lines.emplace_back(sv.substr(pos, cur - pos));
                    pos = cur;
                }
                return lines;
            };

            m_Gui.BeginColumn({.width = full, .height = full, .padding = {.left = 14, .right = 14, .bottom = 12},
                               .align = gui::Align::Center, .justify = gui::Justify::End});
            m_Gui.BeginColumn(
                {.padding = {.left = 14, .top = 7, .right = 14, .bottom = 7}, .gap = 3, .align = gui::Align::Center},
                {.bg            = {0.045f, 0.045f, 0.058f, 0.76f},
                 .corner_radius = {10, 10, 10, 10},
                 .shadow_color  = {0.0f, 0.0f, 0.0f, 0.45f},
                 .shadow_blur   = 12.0f,
                 .shadow_offset = {0.0f, 4.0f}});
            m_Gui.BeginRow({.gap = 6, .align = gui::Align::Center});
            m_Gui.BeginRow({.height = Length::Px(18.0f), .padding = {.left = 7, .right = 7}, .align = gui::Align::Center},
                           {.bg = accent_soft, .corner_radius = {9, 9, 9, 9}});
            m_Gui.Label(EmotionName(m_Facial.Emotion()), {.font_size = font_xs, .color = accent_text});
            m_Gui.End();
            if (!m_LastUserPrompt.empty()) {
                const auto prompt_lines = wrap_utf8(std::format("你: {}", m_LastUserPrompt), mobile ? 22 : 38);
                if (!prompt_lines.empty()) {
                    m_Gui.Label(prompt_lines.front(), {.font_size = font_xs, .color = text_dim});
                }
            }
            m_Gui.End();
            const auto ja_lines = wrap_utf8(m_Facial.CurrentSubtitle(), mobile ? 21 : 34);
            for (const auto& line : ja_lines) {
                m_Gui.Label(line, {.font_size = mobile ? font_md : font_lg, .color = text_hi});
            }
            if (!m_SubtitleZh.empty()) {
                for (const auto& line : wrap_utf8(m_SubtitleZh, mobile ? 24 : 40))
                    m_Gui.Label(line, {.font_size = mobile ? font_xs : font_sm, .color = text_mid});
            }
            m_Gui.End();
            m_Gui.End();
        }
        m_Gui.End();
    };

    struct TagDef {
        const char* id;
        const char* label;
    };

    // ── NLE Transport Bar + Multi-Track Timeline (Desktop & Mobile) ──────
    const auto draw_nle_timeline = [&](bool compact_mobile) {
        if (!m_ShowAcoustics) return;

        // Pure-GPU 60/120fps GPU-clipped continuous timeline viewport (3 batched draw calls total!):
        // - Pass 0: Overscanned 1:1 Retina pure-signal strip [y_audio_top..y_timbre_bot] (44.1kHz raw PCM detail, async GPU CopyPass!)
        // - Pass 1: ALL solid/vector boxes (ruler bed, ticks, phoneme chips, scrims, handles, playhead) -> 1 GPU draw call!
        // - Pass 2: ALL native FreeType text labels (ruler timestamps, clip badges, phoneme letters, range pill) -> 1 GPU draw call!
        const auto draw_timeline_canvas = [&](Length h_len) {
            float cw = compact_mobile ? 380.0f : 800.0f;
            float ch = 0.0f;
            if (const auto found = prev_controls.find("acoustic_canvas"); found != prev_controls.end()) {
                if (found->second.rect.z > 20.0f) cw = found->second.rect.z;
                if (found->second.rect.w > 20.0f) ch = found->second.rect.w;
            }
            const double view_t0   = std::max(0.0, static_cast<double>(m_TimelineScrollSec) - static_cast<double>(kTimelinePadL) / static_cast<double>(m_TimelinePxPerSec));
            const double view_span = std::max(0.10, static_cast<double>(cw) / static_cast<double>(m_TimelinePxPerSec));
            const auto   sig_tex   = m_AcousticViz.RenderSignalWindow(
                tl.clips, tl.revision, view_t0, view_span,
                m_TimelinePxPerSec, cw, m_App.GetDpiRatio());
            const double win_s = m_AcousticViz.CachedWinStartSec();
            const double win_e = m_AcousticViz.CachedWinEndSec();

            const auto x_of_sec = [&](double sec) -> float {
                return static_cast<float>(static_cast<double>(kTimelinePadL) + (sec - static_cast<double>(m_TimelineScrollSec)) * static_cast<double>(m_TimelinePxPerSec));
            };
            const float img_x = x_of_sec(win_s);
            const float img_w = std::max(1.0f, static_cast<float>((win_e - win_s) * static_cast<double>(m_TimelinePxPerSec)));

            const auto compute_band_ys = [&](float h_val) {
                struct BandYs {
                    float ruler_bot  = 18.0f;
                    float audio_top  = 22.0f;
                    float audio_bot  = 100.0f;
                    float timbre_top = 104.0f;
                    float timbre_bot = 132.0f;
                    float phn_top    = 136.0f;
                    float phn_bot    = 152.0f;
                };
                BandYs b;
                b.ruler_bot  = std::clamp(h_val * (42.0f / 440.0f), 15.0f, 24.0f);
                const float phn_h = std::clamp(h_val * (52.0f / 440.0f), 18.0f, 30.0f);
                b.phn_bot    = std::max(b.ruler_bot + 40.0f, h_val - 4.0f);
                b.phn_top    = b.phn_bot - phn_h;
                b.audio_top  = b.ruler_bot + 4.0f;
                b.timbre_bot = std::max(b.audio_top + 32.0f, b.phn_top - 4.0f);
                const float sig_h = b.timbre_bot - b.audio_top;
                b.audio_bot  = b.audio_top + sig_h * (222.0f / 312.0f);
                b.timbre_top = b.audio_top + sig_h * (234.0f / 312.0f);
                return b;
            };
            const auto  bands        = compute_band_ys(ch > 20.0f ? ch : m_TimelineCanvasHeight);
            const float y_ruler_bot  = bands.ruler_bot;
            const float y_audio_top  = bands.audio_top;
            const float y_audio_bot  = bands.audio_bot;
            const float y_timbre_top = bands.timbre_top;
            const float y_timbre_bot = bands.timbre_bot;
            const float y_phn_top    = bands.phn_top;
            const float y_phn_bot    = bands.phn_bot;

            m_Gui.BeginScrollArea("acoustic_canvas", {
                .layout = {.direction = gui::Direction::Overlay, .width = full, .height = h_len},
                .box    = {},
            });

            // Pass 0: Pure Audio+Timbre signal strip (1 GPU image draw call!)
            m_Gui.Image("acoustic_canvas_img", sig_tex, {
                .layout = {.width         = Length::Px(img_w),
                           .height        = (ch > 20.0f) ? Length::Px(std::max(10.0f, y_timbre_bot - y_audio_top)) : Length::Percent(71.0f),
                           .anchor        = gui::HudAnchor::TopLeft,
                           .anchor_offset = {img_x, (ch > 20.0f) ? y_audio_top : 14.0f}},
                .box    = {},
            });

            if (cw > 20.0f && ch > 20.0f) {
                const auto overlay_box = [&](float x, float y, float w, float h, gui::BoxStyle box) {
                    if (w <= 0.1f || h <= 0.1f) return;
                    m_Gui.BeginRow({.width = Length::Px(w), .height = Length::Px(h),
                                    .anchor = gui::HudAnchor::TopLeft, .anchor_offset = {x, y}},
                                   box);
                    m_Gui.End();
                };

                struct DeferredLabel {
                    float       x         = 0.0f;
                    float       y         = 0.0f;
                    float       w         = 0.0f;  // <= 0 means Fit
                    float       h         = 14.0f;
                    float       font_size = 9.0f;
                    bool        center    = false;
                    math::Color color{};
                    std::string text;
                };
                std::vector<DeferredLabel> deferred_labels;
                deferred_labels.reserve(48);

                // ── PASS 1: ALL SOLID / VECTOR BOXES (batched into 1 single GPU draw call!) ──

                // 1a. Top Timecode Ruler bed + bottom hairline + ticks + vertical guides
                overlay_box(0.0f, 0.0f, cw, y_ruler_bot, {.bg = {0.075f, 0.075f, 0.090f, 1.0f}});
                overlay_box(0.0f, std::max(0.0f, y_ruler_bot - 1.0f), cw, 1.0f, {.bg = {1.0f, 1.0f, 1.0f, 0.08f}});

                double major_s = 10.0;
                for (double cand : {0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0}) {
                    if (cand * static_cast<double>(m_TimelinePxPerSec) >= 68.0) {
                        major_s = cand;
                        break;
                    }
                }
                const double minor_s = major_s / 5.0;
                const double vis_t0  = std::max(0.0, view_t0 - minor_s);
                const double vis_t1  = view_t0 + view_span + major_s;
                const int    k_min   = std::max(0, static_cast<int>(std::floor(vis_t0 / minor_s)));
                const int    k_max   = static_cast<int>(std::ceil(vis_t1 / minor_s));
                for (int k = k_min; k <= k_max; ++k) {
                    const double t  = static_cast<double>(k) * minor_s;
                    const float  tx = x_of_sec(t);
                    if (tx < -4.0f || tx > cw + 4.0f) continue;
                    const bool  is_major = (k % 5 == 0);
                    const float tick_h   = is_major ? 6.0f : 3.0f;
                    overlay_box(tx, y_ruler_bot - tick_h, 1.0f, tick_h, {.bg = {1.0f, 1.0f, 1.0f, is_major ? 0.40f : 0.16f}});
                    if (is_major) {
                        overlay_box(tx, y_audio_top + 2.0f, 1.0f, y_audio_bot - y_audio_top - 4.0f, {.bg = {1.0f, 1.0f, 1.0f, 0.032f}});
                        overlay_box(tx, y_timbre_top + 2.0f, 1.0f, y_timbre_bot - y_timbre_top - 4.0f, {.bg = {1.0f, 1.0f, 1.0f, 0.028f}});
                        auto lbl = (major_s >= 1.0) ? std::format("{:.0f}s", t)
                                                    : (major_s < 0.09 ? std::format("{:.2f}s", t) : std::format("{:.1f}s", t));
                        deferred_labels.push_back({
                            .x         = tx + 3.0f,
                            .y         = 0.5f,
                            .w         = 0.0f,
                            .h         = std::max(10.0f, y_ruler_bot - 4.0f),
                            .font_size = compact_mobile ? 8.5f : 9.0f,
                            .center    = false,
                            .color     = {0.72f, 0.74f, 0.80f, 0.92f},
                            .text      = std::move(lbl),
                        });
                    }
                }

                // 1b. Subtle Multi-Clip Index Badge backgrounds (#1, #2, #3...)
                for (std::size_t ci = 0; ci < tl.clips.size(); ++ci) {
                    const auto& clip = tl.clips[ci];
                    if (clip.end_sec < vis_t0 || clip.start_sec > vis_t1) continue;
                    const float cx0 = x_of_sec(clip.start_sec);
                    const float cx1 = x_of_sec(clip.end_sec);
                    if (cx1 - cx0 >= 38.0f) {
                        const float bx = std::clamp(cx0 + 4.0f, 4.0f, std::max(4.0f, cx1 - 24.0f));
                        if (bx < cx1 - 18.0f && bx < cw - 12.0f) {
                            const auto  tag_str = std::format("#{}", ci + 1);
                            const float bw      = (ci + 1 >= 10) ? 24.0f : 19.0f;
                            overlay_box(bx, y_audio_top + 3.5f, bw, 13.0f, {.bg = {0.035f, 0.060f, 0.070f, 0.78f}, .corner_radius = {3, 3, 3, 3}});
                            deferred_labels.push_back({
                                .x         = bx,
                                .y         = y_audio_top + 3.5f,
                                .w         = bw,
                                .h         = 13.0f,
                                .font_size = 8.0f,
                                .center    = true,
                                .color     = {0.62f, 0.94f, 0.90f, 0.88f},
                                .text      = tag_str,
                            });
                        }
                    }
                }

                // 1c. Phoneme Chip rounded boxes + colored top accent bars
                const float phn_h = std::max(10.0f, y_phn_bot - y_phn_top);
                for (const auto& clip : tl.clips) {
                    if (!clip.snapshot || clip.end_sec < vis_t0 || clip.start_sec > vis_t1) continue;
                    for (const auto& sp : clip.snapshot->spans) {
                        const double st0 = clip.start_sec + sp.start_ms * 0.001;
                        const double st1 = clip.start_sec + sp.end_ms * 0.001;
                        if (st1 < vis_t0 || st0 > vis_t1) continue;
                        const float px0 = x_of_sec(st0);
                        const float px1 = x_of_sec(st1);
                        const float pw  = px1 - px0;
                        if (pw < 2.2f || px1 < -2.0f || px0 > cw + 2.0f) continue;

                        math::Color fill{0.105f, 0.108f, 0.132f, 0.96f};
                        math::Color top_bar{0.42f, 0.44f, 0.50f, 0.55f};
                        math::Color stroke{1.0f, 1.0f, 1.0f, 0.06f};
                        math::Color txt{0.84f, 0.86f, 0.91f, 0.92f};

                        if (sp.is_pause) {
                            fill    = {0.075f, 0.075f, 0.090f, 0.72f};
                            top_bar = {0.30f, 0.31f, 0.36f, 0.28f};
                            txt     = {0.48f, 0.50f, 0.56f, 0.50f};
                        } else if (sp.is_raw_cons) {
                            fill    = {0.145f, 0.115f, 0.095f, 0.94f};
                            top_bar = {0.98f, 0.57f, 0.24f, 0.82f};
                            txt     = {0.98f, 0.88f, 0.78f, 0.94f};
                        } else if (sp.is_vowel && !sp.is_devoiced) {
                            fill    = {0.088f, 0.135f, 0.145f, 0.94f};
                            top_bar = {0.145f, 0.835f, 0.765f, 0.80f};
                            txt     = {0.86f, 0.98f, 0.96f, 0.96f};
                        } else {
                            fill    = {0.125f, 0.112f, 0.165f, 0.94f};
                            top_bar = {0.66f, 0.55f, 0.98f, 0.78f};
                            txt     = {0.92f, 0.88f, 1.00f, 0.92f};
                        }

                        const float pad     = (pw > 8.0f) ? 1.0f : 0.4f;
                        const float bx      = px0 + pad;
                        const float bw      = std::max(1.4f, pw - 2.0f * pad);
                        const float draw_x0 = std::max(bx, -8.0f);
                        const float draw_x1 = std::min(bx + bw, cw + 8.0f);
                        const float draw_w  = draw_x1 - draw_x0;
                        if (draw_w >= 1.2f) {
                            overlay_box(draw_x0, y_phn_top, draw_w, phn_h, {.bg = fill, .border_color = stroke, .border_width = 0.75f, .corner_radius = {4, 4, 4, 4}});
                            if (draw_w >= 5.0f) {
                                overlay_box(draw_x0 + 2.0f, y_phn_top, draw_w - 4.0f, 2.0f, {.bg = top_bar, .corner_radius = {1, 1, 1, 1}});
                            }
                        }
                        if (m_TimelinePxPerSec >= 320.0f && !sp.is_pause && pw >= 12.0f && px0 >= 1.0f && px0 <= cw - 1.0f) {
                            overlay_box(px0, y_audio_top + 2.0f, 1.0f, y_timbre_bot - y_audio_top - 4.0f, {.bg = {1.0f, 1.0f, 1.0f, 0.055f}});
                        }
                        const float lbl_x0 = std::max(bx + 1.5f, 4.0f);
                        const float lbl_x1 = std::min(bx + bw - 1.5f, cw - 4.0f);
                        const float lbl_w  = lbl_x1 - lbl_x0;
                        if (!sp.label.empty() && !sp.is_pause && lbl_w >= 11.0f) {
                            deferred_labels.push_back({
                                .x         = lbl_x0,
                                .y         = y_phn_top,
                                .w         = lbl_w,
                                .h         = phn_h,
                                .font_size = compact_mobile ? 9.0f : 9.5f,
                                .center    = true,
                                .color     = txt,
                                .text      = sp.label,
                            });
                        }
                    }
                }

                // 1d. Range Trim Overlay boxes (scrims, rose rails, thick || handles, ruler pill box)
                if (has_range) {
                    const float sx0 = x_of_sec(sel_s_sec);
                    const float sx1 = x_of_sec(sel_e_sec);
                    if (sx1 > sx0 + 1.0f) {
                        const math::Color scrim{0.025f, 0.025f, 0.035f, 0.50f};
                        const float       ls_x = std::clamp(sx0, 0.0f, cw);
                        const float       rs_x = std::clamp(sx1, 0.0f, cw);
                        if (ls_x > 0.5f) overlay_box(0.0f, y_audio_top, ls_x, y_phn_bot - y_audio_top, {.bg = scrim});
                        if (cw - rs_x > 0.5f) overlay_box(rs_x, y_audio_top, cw - rs_x, y_phn_bot - y_audio_top, {.bg = scrim});

                        overlay_box(sx0, y_audio_top, sx1 - sx0, y_phn_bot - y_audio_top, {.bg = {0.957f, 0.247f, 0.369f, 0.085f}});
                        overlay_box(sx0, y_audio_top, sx1 - sx0, 2.0f, {.bg = rose});
                        overlay_box(sx0, y_phn_bot - 2.0f, sx1 - sx0, 2.0f, {.bg = {0.957f, 0.247f, 0.369f, 0.90f}});
                        overlay_box(sx0, std::max(0.0f, y_ruler_bot - 2.5f), sx1 - sx0, 2.5f, {.bg = rose});

                        overlay_box(sx0 - 0.75f, y_audio_bot, 1.5f, y_phn_bot - y_audio_bot, {.bg = {0.957f, 0.247f, 0.369f, 0.92f}});
                        overlay_box(sx1 - 0.75f, y_audio_bot, 1.5f, y_phn_bot - y_audio_bot, {.bg = {0.957f, 0.247f, 0.369f, 0.92f}});

                        const float hw = compact_mobile ? 8.0f : 7.0f;
                        const float hh = std::max(10.0f, y_audio_bot - y_audio_top);
                        const auto  draw_handle = [&](float hx, bool is_left) {
                            const float bx = is_left ? (hx - hw + 1.0f) : (hx - 1.0f);
                            overlay_box(bx, y_audio_top, hw, hh, {
                                .bg            = rose,
                                .corner_radius = is_left ? math::vec4f{4, 1, 1, 4} : math::vec4f{1, 4, 4, 1},
                                .shadow_color  = {0.957f, 0.247f, 0.369f, 0.35f},
                                .shadow_blur   = 4.0f,
                            });
                            const float gx = bx + hw * 0.5f;
                            const float gy = y_audio_top + hh * 0.5f - 8.0f;
                            overlay_box(gx - 1.6f, gy, 1.1f, 16.0f, {.bg = {1.0f, 1.0f, 1.0f, 0.92f}, .corner_radius = {0.5f, 0.5f, 0.5f, 0.5f}});
                            overlay_box(gx + 0.5f, gy, 1.1f, 16.0f, {.bg = {1.0f, 1.0f, 1.0f, 0.92f}, .corner_radius = {0.5f, 0.5f, 0.5f, 0.5f}});
                        };
                        draw_handle(sx0, true);
                        draw_handle(sx1, false);

                        const auto  pill_txt = std::format("{:.2f}–{:.2f}s", sel_s_sec, sel_e_sec);
                        const float pill_w   = compact_mobile ? 64.0f : 70.0f;
                        const float px_pill  = std::clamp(0.5f * (sx0 + sx1) - 0.5f * pill_w, 4.0f, std::max(4.0f, cw - pill_w - 4.0f));
                        const float pill_h   = std::clamp(y_ruler_bot - 4.0f, 12.0f, 18.0f);
                        const float pill_y   = std::max(1.0f, (y_ruler_bot - pill_h) * 0.45f);
                        overlay_box(px_pill, pill_y, pill_w, pill_h, {
                            .bg            = {0.22f, 0.07f, 0.10f, 0.96f},
                            .border_color  = {0.98f, 0.38f, 0.48f, 0.85f},
                            .border_width  = 1.0f,
                            .corner_radius = {4, 4, 4, 4},
                        });
                        deferred_labels.push_back({
                            .x         = px_pill,
                            .y         = pill_y,
                            .w         = pill_w,
                            .h         = pill_h,
                            .font_size = compact_mobile ? 8.5f : 9.0f,
                            .center    = true,
                            .color     = rose_text,
                            .text      = pill_txt,
                        });
                    }
                }

                // 1e. Desktop Hover Scrub Hairline
                if (!compact_mobile && m_AcousticHoverSec >= 0.0) {
                    const float hx = x_of_sec(m_AcousticHoverSec);
                    overlay_box(hx - 0.5f, y_ruler_bot, 1.0f, y_phn_bot - y_ruler_bot, {.bg = {1.0f, 1.0f, 1.0f, 0.28f}});
                }

                // 1f. Mark Mode Rose Active Border
                if (m_MarkMode) {
                    const math::Color mode_edge{0.957f, 0.247f, 0.369f, 0.88f};
                    overlay_box(0.0f, 0.0f, cw, 2.0f, {.bg = mode_edge});
                    overlay_box(0.0f, ch - 2.0f, cw, 2.0f, {.bg = mode_edge});
                    overlay_box(0.0f, 0.0f, 2.0f, ch, {.bg = mode_edge});
                    overlay_box(cw - 2.0f, 0.0f, 2.0f, ch, {.bg = mode_edge});
                }

                // ── PASS 2: ALL NATIVE FREETYPE TEXT LABELS (batched into 1 single GPU draw call!) ──
                for (const auto& dl : deferred_labels) {
                    m_Gui.BeginRow({.width         = (dl.w > 0.1f) ? Length::Px(dl.w) : Length::Fit(),
                                    .height        = Length::Px(dl.h),
                                    .align         = gui::Align::Center,
                                    .justify       = dl.center ? gui::Justify::Center : gui::Justify::Start,
                                    .anchor        = gui::HudAnchor::TopLeft,
                                    .anchor_offset = {dl.x, dl.y}},
                                   {});
                    m_Gui.Label(dl.text, {.font_size = dl.font_size,
                                          .color     = dl.color,
                                          .align     = dl.center ? gui::Align::Center : gui::Align::Start});
                    m_Gui.End();
                }

                // ── PASS 3: PLAYHEAD ON TOP OF EVERYTHING (4 solid boxes -> 1 draw call!) ──
                if (tl.playhead_sec >= 0.0) {
                    const float px = x_of_sec(tl.playhead_sec);
                    overlay_box(px - 1.0f, std::max(0.0f, y_ruler_bot - 3.0f), 2.0f, y_phn_bot - y_ruler_bot + 5.0f, {
                        .bg           = {0.98f, 0.99f, 1.00f, 0.98f},
                        .shadow_color = {0.0f, 0.0f, 0.0f, 0.55f},
                        .shadow_blur  = 3.0f,
                    });
                    const float cap_w = compact_mobile ? 10.0f : 11.0f;
                    const float cap_h = std::clamp(y_ruler_bot - 3.0f, 10.0f, 15.0f);
                    overlay_box(px - cap_w * 0.5f, 1.5f, cap_w, cap_h, {
                        .bg            = {0.98f, 0.99f, 1.00f, 0.98f},
                        .corner_radius = {3.0f, 3.0f, cap_w * 0.48f, cap_w * 0.48f},
                        .shadow_color  = {0.0f, 0.0f, 0.0f, 0.45f},
                        .shadow_blur   = 3.0f,
                    });
                    overlay_box(px - 2.0f, 1.5f + cap_h * 0.35f, 4.0f, 4.0f, {
                        .bg            = m_HoldRefActive ? amber : (is_paused ? rose : accent),
                        .corner_radius = {2, 2, 2, 2},
                    });
                    const float f0_frac = AcousticCanvasRenderer::SampleF0AudioFrac(tl.clips, tl.playhead_sec);
                    if (f0_frac >= 0.0f) {
                        const float fy = y_audio_top + f0_frac * (y_audio_bot - y_audio_top);
                        overlay_box(px - 4.0f, fy - 4.0f, 8.0f, 8.0f, {
                            .bg            = {1.0f, 1.0f, 1.0f, 0.98f},
                            .border_color  = accent,
                            .border_width  = 1.6f,
                            .corner_radius = {4, 4, 4, 4},
                            .shadow_color  = {0.133f, 0.827f, 0.773f, 0.60f},
                            .shadow_blur   = 6.0f,
                        });
                    }
                }
            }
            m_Gui.End();
        };

        // Sleek CapCut / DaVinci Resolve Pull-Up Resize Handle (drag vertically or tap to expand/collapse!)
        const auto draw_splitter_handle = [&](bool is_mob) {
            m_Gui.BeginScrollArea("timeline_splitter", {
                .layout = {.direction = gui::Direction::Row,
                           .width     = full,
                           .height    = Length::Px(is_mob ? 16.0f : 10.0f),
                           .align     = gui::Align::Center,
                           .justify   = gui::Justify::Center},
                .box    = {.bg = bg_chrome},
            });
            m_Gui.BeginRow({.width  = Length::Px(is_mob ? 40.0f : 44.0f),
                            .height = Length::Px(is_mob ? 4.0f : 3.5f)},
                           {.bg            = m_DraggingTimelineHeight ? accent : math::Color{1.0f, 1.0f, 1.0f, 0.24f},
                            .corner_radius = {2, 2, 2, 2}});
            m_Gui.End();
            m_Gui.End();
        };

        if (compact_mobile) {
            if (!ime_open) {
                draw_splitter_handle(true);

                // Mobile Transport Strip directly under 3D preview (CapCut Mobile style!)
                m_Gui.BeginRow(
                    {.width = full, .height = Length::Px(40.0f),
                     .padding = {.left = 10, .right = 10}, .gap = 6,
                     .align = gui::Align::Center, .justify = gui::Justify::SpaceBetween},
                    {.bg = bg_chrome});
                {
                    // Left: Crisp Timecode or Active Range Duration (+ 1-tap Zoom Reset pill when zoomed)
                    m_Gui.BeginRow({.gap = 4, .align = gui::Align::Center});
                    if (has_range) {
                        m_Gui.BeginRow({.height = Length::Px(22.0f), .padding = {.left = 7, .right = 7}, .align = gui::Align::Center},
                                       {.bg = rose_soft, .corner_radius = {6, 6, 6, 6}});
                        m_Gui.Label(std::format("{:.2f}–{:.2f}s", sel_s_sec, sel_e_sec), {.font_size = font_sm, .color = rose_text});
                        m_Gui.End();
                    } else {
                        m_Gui.Label(format_tc(cur_sec), {.font_size = font_md, .color = text_hi});
                        m_Gui.Label(std::format("/ {}", format_tc(dur_sec)), {.font_size = font_xs, .color = text_dim});
                    }
                    if (std::abs(zoom_mult - 1.0f) > 0.08f) {
                        if (m_Gui.Button("mk_zoom_rst", std::format("{:.1f}x", zoom_mult), make_ghost_btn(false, false, 22.0f))) {
                            m_TimelinePxPerSec = default_px_per_sec;
                        }
                    }
                    m_Gui.End();

                    // Center: High-Contrast Play / Pause / Resume / Loop Sel + Hold-to-Reference ("原声") A/B Button
                    m_Gui.BeginRow({.gap = 4, .align = gui::Align::Center});
                    if (m_Gui.Button("mk_play", play_btn_label(), play_btn_style(26.0f))) {
                        do_play_pause();
                    }
                    (void)m_Gui.Button("mk_hold_ref", ref_btn_label(), ref_btn_style(26.0f));
                    m_Gui.End();

                    // Right: Mark Mode Toggle + In / Out + Clear
                    m_Gui.BeginRow({.gap = 4, .align = gui::Align::Center});
                    if (m_Gui.Button("mk_quick", "● Mark", mark_btn_style(26.0f))) do_toggle_mark_mode();
                    if (m_Gui.Button("mk_in", "In", make_ghost_btn(false, false, 26.0f))) do_set_in();
                    if (m_Gui.Button("mk_out", "Out", make_ghost_btn(false, false, 26.0f))) do_set_out();
                    if (has_range && m_Gui.Button("mk_clr", "×", make_ghost_btn(false, false, 26.0f))) {
                        m_SelStartSec = m_SelEndSec = -1.0;
                        m_LocalFeedback.clear();
                    }
                    m_Gui.End();
                }
                m_Gui.End();

                // Full-Bleed Multi-Track NLE Timeline Canvas (pull-up expandable!) + Pure-GPU 120fps Playhead/Trim Overlay
                m_Gui.BeginColumn({.width = full, .height = Length::Px(m_TimelineCanvasHeight), .padding = {.top = 2, .bottom = 2}}, {.bg = bg_canvas});
                draw_timeline_canvas(full);
                m_Gui.End();
            }

            // CapCut-style Bottom Chat + Issue Triage Bar
            m_Gui.BeginColumn({.width = full, .padding = {.left = 10, .top = 7, .right = 10, .bottom = 7}, .gap = 6}, {.bg = bg_chrome});
            {
                // Always-visible In-App Chat TextField (native Android IME + Desktop IME via PlatformHost)
                if (m_CsClient.IsEnabled()
#if !defined(__ANDROID__)
                    || m_LlmBridge.IsRunning()
#endif
                ) {
                    const bool chat_busy = m_CsClient.IsBusy() || m_Facial.IsLiveSpeaking();
                    m_Gui.BeginRow({.width = full, .gap = 6, .align = gui::Align::Center});
                    m_Gui.BeginOverlay({.width = full, .height = Length::Px(34.0f)});
                    const auto mob_field = m_Gui.TextField("chat_input", m_ChatInput, {
                        .layout       = {.width = full, .height = Length::Px(34.0f)},
                        .box          = {.bg = bg_recessed, .border_color = m_CsClient.IsBusy() ? accent : hairline, .border_width = 1.0f, .corner_radius = {17, 17, 17, 17}},
                        .text         = {.font_size = font_md, .color = text_hi},
                        .text_padding = {12, 6},
                    });
                    if (m_ChatInput.empty() && !mob_field.focused) {
                        m_Gui.BeginRow({.width = full, .height = full, .padding = {.left = 12, .right = 12}, .align = gui::Align::Center});
                        m_Gui.Label(m_CsClient.IsBusy() ? "初音思考中…" : "跟初音打字对话…",
                                    {.font_size = font_md, .color = m_CsClient.IsBusy() ? accent_text : text_dim});
                        m_Gui.End();
                    }
                    m_Gui.End();

                    bool mob_send = false;
                    if (chat_busy && m_ChatInput.empty()) {
                        if (m_Gui.Button("chat_stop", "打断", make_solid_cta(rose, text_hi, false, 34.0f))) {
                            StopScript(true);
                            m_CsClient.Interrupt();
                            m_Facial.ClearLiveSpeech();
                        }
                    } else {
                        mob_send = m_Gui.Button("chat_send", "发送", make_solid_cta(accent, accent_solid_txt, false, 34.0f));
                    }
                    if ((mob_field.submitted || mob_send) && !m_ChatInput.empty()) {
                        SubmitChatPrompt(m_ChatInput);
                        m_ChatInput.clear();
                    }
                    m_Gui.End();
                }

                if (!ime_open) {
                    m_Gui.BeginRow({.width = full, .gap = 6, .align = gui::Align::Center});
                    // Recessed Segmented Issue Tag Selector
                    m_Gui.BeginRow({.width = full, .padding = {.left = 3, .top = 3, .right = 3, .bottom = 3}, .gap = 2}, seg_track_box);
                    constexpr std::array<TagDef, 4> kMobTags{{{"pop", "Pop"}, {"pitch", "Pitch"}, {"timbre", "Timbre"}, {"cut", "Cut"}}};
                    for (const auto& t : kMobTags) {
                        const bool on = (m_IssueTag == t.id);
                        if (m_Gui.Button(std::format("tag_{}", t.id), t.label, make_seg_btn(on, true, 26.0f, on ? rose_soft : math::Color{}))) {
                            m_IssueTag = t.id;
                        }
                    }
                    m_Gui.End();

                    if (m_Gui.Button("mk_send", "Send",
                                     has_range ? make_solid_cta(rose, text_hi, false, 32.0f) : make_ghost_btn(false, false, 32.0f))) {
                        do_send_report();
                    }
                    m_Gui.End();

                    // Clean compact bottom status & quick-speak row
                    m_Gui.BeginRow({.width = full, .height = Length::Px(26.0f), .gap = 6, .align = gui::Align::Center, .justify = gui::Justify::SpaceBetween});
                    if (!status_msg.empty()) {
                        m_Gui.BeginRow({.gap = 5, .align = gui::Align::Center});
                        m_Gui.BeginRow({.width = Length::Px(6.0f), .height = Length::Px(6.0f)},
                                       {.bg = status_msg.starts_with("Send failed") ? rose : accent, .corner_radius = {3, 3, 3, 3}});
                        m_Gui.End();
                        m_Gui.Label(status_msg, {.font_size = font_sm, .color = status_msg.starts_with("Send failed") ? rose_text : accent_text});
                        m_Gui.End();
                    } else {
                        m_Gui.Label("Neural · Miku V4X 48k", {.font_size = font_sm, .color = text_dim});
                    }

                    if (m_CsClient.IsEnabled()) {
                        m_Gui.BeginRow({.gap = 4, .align = gui::Align::Center});
                        if (m_Gui.Button("cs_greet", "Bench", make_ghost_btn(m_CsClient.IsBusy(), false, 24.0f))) {
                            m_LastUserPrompt.clear();
                            StopScript(false);
                            m_CsClient.SpeakRemoteAsync("こんにちは！ミクだよ、よろしくね！今日も一緒に楽しく話そうね！",
                                                        EmotionPreset::Happy, "你好呀！我是初音，请多关照！今天也一起开心地聊天吧！");
                        }
                        if (m_Gui.Button("cs_emo", "Emo", make_ghost_btn(false, false, 24.0f))) {
                            m_LastUserPrompt.clear();
                            StopScript(false);
                            m_CsClient.SpeakRemoteAsync("えっ、ほんとに！？すごく嬉しいな！ちょっと照れちゃうけど、ありがとう！",
                                                        EmotionPreset::Surprised, "诶，真的吗！？好开心呀！稍微有点害羞，谢谢你！");
                        }
                        if (m_Gui.Button("cs_stop", "Stop", make_ghost_btn(false, false, 24.0f))) {
                            StopScript(true);
                            m_CsClient.Interrupt();
                            m_Facial.ClearLiveSpeech();
                        }
                        m_Gui.End();
                    }
                    m_Gui.End();
                }
            }
            m_Gui.End();
            return;
        }

        draw_splitter_handle(false);

        // ── Desktop NLE Transport Bar (DaVinci Resolve / FCP style — fits comfortably at >= 1200px!) ──
        m_Gui.BeginRow(
            {.width = full, .height = Length::Px(40.0f),
             .padding = {.left = 10, .right = 10}, .gap = 8,
             .align = gui::Align::Center, .justify = gui::Justify::SpaceBetween},
            {.bg = bg_chrome});
        {
            // Left: Crisp Timecode (+ 1-click Zoom Reset pill when zoomed)
            m_Gui.BeginRow({.gap = 6, .align = gui::Align::Center});
            m_Gui.Label(format_tc(cur_sec), {.font_size = font_lg, .color = text_hi});
            m_Gui.Label(std::format("/ {}", format_tc(dur_sec)), {.font_size = font_sm, .color = text_dim});
            if (std::abs(zoom_mult - 1.0f) > 0.08f) {
                if (m_Gui.Button("mk_zoom_rst", std::format("{:.1f}x", zoom_mult), make_ghost_btn(false, false, 22.0f))) {
                    m_TimelinePxPerSec = default_px_per_sec;
                }
            }
            m_Gui.End();

            // Center: Iconic Transport & Range Controls (Play / Pause / Resume / Loop Sel + Mark Mode Toggle)
            m_Gui.BeginRow({.gap = 5, .align = gui::Align::Center});
            if (m_Gui.Button("mk_in", "In", make_ghost_btn(false, false, 26.0f))) do_set_in();
            if (m_Gui.Button("mk_play", play_btn_label(), play_btn_style(26.0f))) {
                do_play_pause();
            }
            (void)m_Gui.Button("mk_hold_ref", ref_btn_label(), ref_btn_style(26.0f));
            if (m_Gui.Button("mk_out", "Out", make_ghost_btn(false, false, 26.0f))) do_set_out();
            if (m_Gui.Button("mk_quick", mark_btn_label(), mark_btn_style(26.0f))) do_toggle_mark_mode();
            if (has_range && m_Gui.Button("mk_clr", "×", make_ghost_btn(false, false, 26.0f))) {
                m_SelStartSec = m_SelEndSec = -1.0;
                m_LocalFeedback.clear();
            }
            m_Gui.End();

            // Right: Hover Readout / Report Toast / Live Synth Telemetry
            m_Gui.BeginRow({.gap = 6, .align = gui::Align::Center});
            if (hover_info.valid) {
                const auto f0_str = hover_info.voiced ? std::format("{:.0f}Hz", hover_info.f0_hz) : std::string("UV");
                const auto ph_str = hover_info.phoneme.empty() ? std::string("-") : hover_info.phoneme;
                m_Gui.BeginRow({.height = Length::Px(22.0f), .padding = {.left = 7, .right = 7}, .align = gui::Align::Center},
                               {.bg = bg_recessed, .corner_radius = {6, 6, 6, 6}});
                m_Gui.Label(std::format("/{}/ {}", ph_str, f0_str), {.font_size = font_sm, .color = accent_text});
                m_Gui.End();
            } else if (!status_msg.empty()) {
                m_Gui.BeginRow({.width = Length::Px(6.0f), .height = Length::Px(6.0f)},
                               {.bg = status_msg.starts_with("Send failed") ? rose : accent, .corner_radius = {3, 3, 3, 3}});
                m_Gui.End();
                m_Gui.Label(status_msg, {.font_size = font_sm, .color = status_msg.starts_with("Send failed") ? rose_text : accent_text});
            } else if (snap) {
                m_Gui.Label(std::format("{:.1f}ms · {}g", snap->synth_ms, snap->total_grains),
                            {.font_size = font_xs, .color = text_dim});
            }
            m_Gui.End();
        }
        m_Gui.End();

        // ── Desktop Multi-Track Timeline (pull-up expandable!) + Bottom Issue Triage Footer ────
        m_Gui.BeginColumn({.width = full, .height = Length::Px(m_TimelineCanvasHeight), .gap = 1}, {.bg = bg_canvas});
        {
            // Main Timeline Split: Native FreeType Left Track Headers (aligned to dynamic band heights!) | Multi-Track Canvas
            const float desk_canvas_h = std::max(100.0f, m_TimelineCanvasHeight - 39.0f);
            const float dh_ruler      = std::clamp(desk_canvas_h * (42.0f / 440.0f), 15.0f, 24.0f);
            const float dh_phn        = std::clamp(desk_canvas_h * (52.0f / 440.0f), 18.0f, 30.0f) + 4.0f;
            const float dh_sig        = std::max(40.0f, desk_canvas_h - dh_ruler - dh_phn - 3.0f);
            const float dh_audio      = dh_sig * (228.0f / 312.0f);
            const float dh_timbre     = std::max(24.0f, dh_sig - dh_audio);

            m_Gui.BeginRow({.width = full, .height = full, .gap = 1}, {.bg = bg_canvas});
            {
                const auto track_header = [&](float px_h, math::Color bar_col, std::string_view title, std::string_view sub) {
                    m_Gui.BeginRow({.width = full, .height = Length::Px(px_h),
                                    .padding = {.left = 6, .top = 2, .right = 6, .bottom = 2}, .gap = 6, .align = gui::Align::Center},
                                   {.bg = bg_chrome});
                    if (bar_col.a > 0.01f) {
                        m_Gui.BeginRow({.width = Length::Px(3.0f), .height = Length::Px(std::min(22.0f, std::max(10.0f, px_h - 8.0f)))},
                                       {.bg = bar_col, .corner_radius = {2, 2, 2, 2}});
                        m_Gui.End();
                    }
                    m_Gui.BeginColumn({.gap = 1});
                    m_Gui.Label(title, {.font_size = font_xs, .color = bar_col.a > 0.01f ? text_hi : text_dim});
                    if (!sub.empty() && px_h >= 28.0f) m_Gui.Label(sub, {.font_size = 8.5f, .color = text_dim});
                    m_Gui.End();
                    m_Gui.End();
                };

                m_Gui.BeginColumn({.width = Length::Px(82.0f), .height = full, .gap = 1}, {.bg = bg_canvas});
                track_header(dh_ruler, {}, "TIMECODE", "");
                track_header(dh_audio, accent, "AUDIO", "Wave · F0");
                track_header(dh_timbre, soft_col, "TIMBRE", "XSY · BRI");
                track_header(dh_phn, text_mid, "PHONEME", "");
                m_Gui.End();

                draw_timeline_canvas(full);
            }
            m_Gui.End();

            // Clean Bottom Issue Bar: Segmented Issue Tags | Grow Note Input | Solid Rose Send CTA (zero clipping!)
            m_Gui.BeginRow(
                {.width = full, .height = Length::Px(38.0f),
                 .padding = {.left = 10, .right = 10}, .gap = 8,
                 .align = gui::Align::Center},
                {.bg = bg_chrome});
            {
                m_Gui.BeginRow({.padding = {.left = 3, .top = 3, .right = 3, .bottom = 3}, .gap = 2, .align = gui::Align::Center}, seg_track_box);
                constexpr std::array<TagDef, 5> kDeskTags{
                    {{"pop", "Pop"}, {"pitch", "Pitch"}, {"timbre", "Timbre"}, {"cut", "Cut"}, {"noise", "Noise"}}};
                for (const auto& t : kDeskTags) {
                    const bool on = (m_IssueTag == t.id);
                    auto opt      = make_seg_btn(on, false, 22.0f, on ? rose_soft : math::Color{});
                    opt.text_padding = {8.0f, 3.0f};
                    if (m_Gui.Button(std::format("tag_{}", t.id), t.label, opt)) {
                        m_IssueTag = t.id;
                    }
                }
                m_Gui.End();

                (void)m_Gui.TextField("issue_note", m_IssueNote, {
                    .layout       = {.width = full, .height = Length::Px(26.0f)},
                    .box          = {.bg = bg_recessed, .border_color = hairline, .border_width = 1.0f, .corner_radius = {7, 7, 7, 7}},
                    .text         = {.font_size = font_sm, .color = text_hi},
                    .text_padding = {8, 4},
                });

                const auto send_lbl = has_range ? std::format("Send {:.2f}–{:.2f}s", sel_s_sec, sel_e_sec) : std::string("Send Report");
                if (m_Gui.Button("mk_send", send_lbl,
                                 has_range ? make_solid_cta(rose, text_hi, false, 26.0f) : make_ghost_btn(false, false, 26.0f))) {
                    do_send_report();
                }
            }
            m_Gui.End();
        }
        m_Gui.End();
    };

    const auto draw_remote_controls = [&] {
        if (!m_CsClient.IsEnabled()) return;
        m_Gui.BeginRow({.width = full, .height = Length::Px(22.0f), .align = gui::Align::Center, .justify = gui::Justify::SpaceBetween});
        m_Gui.Label("REMOTE SERVER", {.font_size = font_xs, .color = text_dim});
        m_Gui.Label(std::format("{} · {}", m_CsClient.EndpointText(), m_CsClient.StatusText()),
                    {.font_size = font_xs, .color = m_CsClient.IsConnected() ? accent : text_dim});
        m_Gui.End();

        if (mobile) {
            const auto ep      = m_CsClient.EndpointText();
            const auto cf_host = m_CsClient.CloudflareHost();
            m_Gui.BeginRow({.width = full, .padding = {.left = 3, .top = 3, .right = 3, .bottom = 3}, .gap = 2}, seg_track_box);
            if (!cf_host.empty()) {
                if (m_Gui.Button("cs_ep_cf", "CF", make_seg_btn(ep.starts_with("https://"), true, 24.0f)))
                    m_CsClient.SetEndpoint("https://" + cf_host, 443);
            }
            if (m_Gui.Button("cs_ep_ts", "Tailscale", make_seg_btn(ep.starts_with("100.92.200.100"), true, 24.0f)))
                m_CsClient.SetEndpoint("100.92.200.100", 18392);
            if (m_Gui.Button("cs_ep_lan", "LAN", make_seg_btn(ep.starts_with("192.168.71.12"), true, 24.0f)))
                m_CsClient.SetEndpoint("192.168.71.12", 18392);
            if (m_Gui.Button("cs_ep_local", "Local", make_seg_btn(ep.starts_with("127.0.0.1"), true, 24.0f)))
                m_CsClient.SetEndpoint("127.0.0.1", 18392);
            m_Gui.End();
        }
    };

    // ── Platform Layout Split ────────────────────────────────────────────
    if (mobile) {
        draw_viewport();
        draw_nle_timeline(true);

        if (m_DrawerOpen && !ime_open) {
            m_Gui.BeginColumn({.width = full, .padding = {.left = 10, .top = 8, .right = 10, .bottom = 10}, .gap = 7}, {.bg = bg_panel});
            constexpr std::array<EmotionPreset, 8> emotions{
                EmotionPreset::Neutral, EmotionPreset::Happy, EmotionPreset::Surprised, EmotionPreset::Shy,
                EmotionPreset::Sad, EmotionPreset::Angry, EmotionPreset::Wink, EmotionPreset::Starry,
            };
            for (std::size_t row = 0; row < 2; ++row) {
                m_Gui.BeginRow({.width = full, .gap = 5});
                for (std::size_t col = 0; col < 4; ++col) {
                    const auto emo = emotions[row * 4 + col];
                    if (m_Gui.Button(std::format("emo_{}", EmotionName(emo)), EmotionName(emo),
                                     make_ghost_btn(m_Facial.Emotion() == emo && !IsScriptActive(), true, 28.0f))) {
                        StopScript(true);
                        m_Facial.ClearManualOverrides();
                        m_Facial.SetEmotion(emo);
                    }
                }
                m_Gui.End();
            }
            m_Gui.BeginRow({.width = full, .gap = 5});
            if (m_Gui.Button("script_toggle", IsScriptActive() ? "Pause" : "Script", make_ghost_btn(IsScriptActive(), true, 28.0f))) {
                if (IsScriptActive()) StopScript(true);
                else StartScript();
            }
            if (m_Gui.Button("blink_now", "Blink", make_ghost_btn(false, true, 28.0f))) m_Facial.TriggerBlink();
            if (m_Gui.Button("toggle_physics", m_PhysicsEnabled ? "Hair On" : "Hair Off", make_ghost_btn(m_PhysicsEnabled, true, 28.0f)))
                SetPhysicsEnabled(!m_PhysicsEnabled);
            if (m_Gui.Button("reset_morphs", "Reset", make_ghost_btn(false, true, 28.0f))) {
                StopScript(true);
                m_CsClient.ClearTimeline();
#if !defined(__ANDROID__)
                if (m_Tts) m_Tts->ClearTimeline();
#endif
                m_SelStartSec       = -1.0;
                m_SelEndSec         = -1.0;
                m_TimelineScrollSec = 0.0f;
                m_Facial.Reset();
                m_LastUserPrompt.clear();
                m_SubtitleZh.clear();
                StartScript();
            }
            m_Gui.End();
            draw_remote_controls();
            m_Gui.End();
        }
#if defined(__ANDROID__)
        m_Gui.BeginRow({.width = full, .height = Length::Px(std::max(18.0f, m_ImeLiftDp + 6.0f))}, {.bg = bg_chrome});
        m_Gui.End();
#else
        if (m_ImeLiftDp > 0.0f) {
            m_Gui.BeginRow({.width = full, .height = Length::Px(m_ImeLiftDp + 6.0f)}, {.bg = bg_chrome});
            m_Gui.End();
        }
#endif
    } else {
        // ── Desktop NLE Split: [Monitor + Transport + Timeline] | Right Inspector ──
        m_Gui.BeginRow({.width = full, .height = full, .gap = 1});

        m_Gui.BeginColumn({.width = full, .height = full, .gap = 1});
        draw_viewport();
        draw_nle_timeline(false);
        m_Gui.End();

        // Right FCP / DaVinci Resolve Tabbed Inspector (288px, crisp breathing room!)
        m_Gui.BeginScrollArea("inspector_scroll", {
            .layout = {.width = Length::Px(288.0f), .height = full,
                       .padding = {.left = 12, .top = 9, .right = 12, .bottom = 10}, .gap = 7},
            .box    = {.bg = bg_panel},
        });
        {
            const auto divider = [&] {
                m_Gui.BeginRow({.width = full, .height = Length::Px(1.0f)}, {.bg = hairline});
                m_Gui.End();
            };
            const auto section_lbl = [&](std::string_view title) {
                m_Gui.Label(title, {.font_size = font_xs, .color = text_dim});
            };

            // Inspector Segmented Tab Bar (Voice | Face)
            m_Gui.BeginRow({.width = full, .padding = {.left = 3, .top = 3, .right = 3, .bottom = 3}, .gap = 2}, seg_track_box);
            if (m_Gui.Button("tab_voice", "Voice", make_seg_btn(m_InspectorTab == 0, true, 26.0f))) m_InspectorTab = 0;
            if (m_Gui.Button("tab_face", "Face & Rig", make_seg_btn(m_InspectorTab == 1, true, 26.0f))) m_InspectorTab = 1;
            m_Gui.End();

            if (m_InspectorTab == 0) {
#if !defined(__ANDROID__)
                if (m_Tts) {
                    // Engine status indicator
                    m_Gui.BeginRow({.width = full, .gap = 6, .align = gui::Align::Center});
                    m_Gui.BeginRow({.width = Length::Px(7.0f), .height = Length::Px(7.0f)},
                                   {.bg = m_Tts->IsReady() ? accent : text_dim, .corner_radius = {4, 4, 4, 4}});
                    m_Gui.End();
                    m_Gui.Label(m_Tts->StatusText(), {.font_size = font_sm, .color = text_mid});
                    m_Gui.End();

                    divider();
                    section_lbl("SPEECH PROMPT");
                    const auto synth_field = m_Gui.TextField("synth_input", m_SynthInput, {
                        .layout       = {.width = full, .height = Length::Px(30.0f)},
                        .box          = {.bg = bg_recessed, .border_color = hairline, .border_width = 1.0f, .corner_radius = {7, 7, 7, 7}},
                        .text         = {.font_size = font_md, .color = text_hi},
                        .text_padding = {9, 5},
                    });
                    const bool speak_now = m_Gui.Button("tts_speak", "▶  Speak", make_solid_cta(accent, accent_solid_txt, true, 30.0f));
                    m_Gui.BeginRow({.width = full, .gap = 6});
                    if (m_Gui.Button("tts_bench", "Bench", make_ghost_btn(false, true, 26.0f))) {
                        StopScript(false);
                        m_LastUserPrompt.clear();
                        m_SynthInput = "こんにちは！ミクだよ、よろしくね！今日も一緒に楽しく話そうね！";
                        m_Tts->Speak(m_SynthInput, EmotionPreset::Happy, "你好呀！我是初音，请多关照！今天也一起开心地聊天吧！", true);
                    }
                    if (m_Gui.Button("tts_emo", "Emotion", make_ghost_btn(false, true, 26.0f))) {
                        StopScript(false);
                        m_LastUserPrompt.clear();
                        m_SynthInput = "えっ、ほんとに！？すごく嬉しいな！ちょっと照れちゃうけど、ありがとう！";
                        m_Tts->Speak(m_SynthInput, EmotionPreset::Surprised, "诶，真的吗！？好开心呀！稍微有点害羞，谢谢你！", true);
                    }
                    if (m_Gui.Button("tts_stop", "Stop", make_ghost_btn(false, true, 26.0f))) {
                        StopScript(true);
                        m_Tts->Interrupt();
                        m_Facial.ClearLiveSpeech();
                    }
                    m_Gui.End();

                    if ((synth_field.submitted || speak_now) && !m_SynthInput.empty()) {
                        StopScript(false);
                        m_LastUserPrompt.clear();
                        m_Tts->Speak(m_SynthInput, m_Facial.Emotion(), {}, true);
                    }
                }
#endif
                divider();
                section_lbl("QUICK EXPRESSIONS");
                constexpr std::array<EmotionPreset, 8> emotions{
                    EmotionPreset::Neutral, EmotionPreset::Happy, EmotionPreset::Surprised, EmotionPreset::Shy,
                    EmotionPreset::Sad, EmotionPreset::Angry, EmotionPreset::Wink, EmotionPreset::Starry,
                };
                for (std::size_t row = 0; row < 2; ++row) {
                    m_Gui.BeginRow({.width = full, .gap = 5});
                    for (std::size_t col = 0; col < 4; ++col) {
                        const auto emo = emotions[row * 4 + col];
                        if (m_Gui.Button(std::format("emo_{}", EmotionName(emo)), EmotionName(emo),
                                         make_ghost_btn(m_Facial.Emotion() == emo && !IsScriptActive(), true, 26.0f))) {
                            StopScript(true);
                            m_Facial.ClearManualOverrides();
                            m_Facial.SetEmotion(emo);
                        }
                    }
                    m_Gui.End();
                }

                draw_remote_controls();

#if !defined(__ANDROID__)
                if (m_LlmBridge.IsRunning() || m_CsClient.IsEnabled()) {
                    divider();
                    section_lbl(m_CsClient.IsEnabled() ? "REMOTE CHAT" : "AI CHAT");
                    const auto field_res = m_Gui.TextField("chat_input", m_ChatInput, {
                        .layout       = {.width = full, .height = Length::Px(28.0f)},
                        .box          = {.bg = bg_recessed, .border_color = hairline, .border_width = 1.0f, .corner_radius = {7, 7, 7, 7}},
                        .text         = {.font_size = font_md, .color = text_hi},
                        .text_padding = {8, 4},
                    });
                    m_Gui.BeginRow({.width = full, .gap = 6});
                    const bool send_clicked = m_Gui.Button("chat_send", "Send", make_solid_cta(accent, accent_solid_txt, true, 26.0f));
                    if (m_Gui.Button("chat_stop", "Stop", make_ghost_btn(false, true, 26.0f))) {
                        StopScript(true);
                        if (m_CsClient.IsEnabled()) m_CsClient.Interrupt();
                        if (m_LlmBridge.IsRunning()) m_LlmBridge.Interrupt();
                        if (m_Tts) m_Tts->Interrupt();
                        m_Facial.ClearLiveSpeech();
                    }
                    m_Gui.End();
                    if ((field_res.submitted || send_clicked) && !m_ChatInput.empty()) {
                        SubmitChatPrompt(m_ChatInput);
                        m_ChatInput.clear();
                    }
                }
#endif
            } else {
                // ── Face & Rig Inspector Tab ─────────────────────────────
                section_lbl("EXPRESSIONS");
                constexpr std::array<EmotionPreset, 8> emotions{
                    EmotionPreset::Neutral, EmotionPreset::Happy, EmotionPreset::Surprised, EmotionPreset::Shy,
                    EmotionPreset::Sad, EmotionPreset::Angry, EmotionPreset::Wink, EmotionPreset::Starry,
                };
                for (std::size_t row = 0; row < 2; ++row) {
                    m_Gui.BeginRow({.width = full, .gap = 5});
                    for (std::size_t col = 0; col < 4; ++col) {
                        const auto emo = emotions[row * 4 + col];
                        if (m_Gui.Button(std::format("emo_{}", EmotionName(emo)), EmotionName(emo),
                                         make_ghost_btn(m_Facial.Emotion() == emo && !IsScriptActive(), true, 26.0f))) {
                            StopScript(true);
                            m_Facial.ClearManualOverrides();
                            m_Facial.SetEmotion(emo);
                        }
                    }
                    m_Gui.End();
                }

                section_lbl("VISEMES");
                constexpr std::array<Viseme, 6> visemes{Viseme::Silent, Viseme::A, Viseme::I, Viseme::U, Viseme::E, Viseme::O};
                m_Gui.BeginRow({.width = full, .padding = {.left = 3, .top = 3, .right = 3, .bottom = 3}, .gap = 2}, seg_track_box);
                for (const auto v : visemes) {
                    const auto label = (v == Viseme::Silent) ? "-" : VisemeName(v);
                    if (m_Gui.Button(std::format("vis_{}", VisemeName(v)), label,
                                     make_seg_btn(m_Facial.CurrentViseme() == v && v != Viseme::Silent, true, 24.0f))) {
                        StopScript(true);
                        m_Facial.SetManualViseme(v, v == Viseme::Silent ? 0.0f : 0.90f);
                    }
                }
                m_Gui.End();

                divider();
                section_lbl("MORPH WEIGHTS");
                constexpr std::array<std::string_view, 10> morphs{
                    "blink", "smile_eyes", "surprised_eyes", "mouth_a", "mouth_i",
                    "mouth_u", "mouth_e", "mouth_o", "blush", "star_eyes",
                };
                for (const auto name : morphs) {
                    const auto bar_id = std::format("bar_{}", name);
                    if (mouse_down) {
                        if (const auto found = prev_controls.find(bar_id); found != prev_controls.end() && m_Gui.PointerIn(found->second.rect)) {
                            const auto disp = m_Gui.DisplayRect(found->second.rect);
                            if (disp.z > 1.0f) {
                                StopScript(true);
                                m_Facial.SetManualOverride(name, std::clamp((mouse.x - disp.x) / disp.z, 0.0f, 1.0f));
                            }
                        }
                    }
                    const float value = m_Facial.Weight(name);
                    m_Gui.BeginRow({.width = full, .height = Length::Px(18.0f), .gap = 8, .align = gui::Align::Center});
                    m_Gui.BeginRow({.width = Length::Px(90.0f), .height = full, .align = gui::Align::Center});
                    m_Gui.Label(name, {.font_size = font_sm, .color = text_mid});
                    m_Gui.End();
                    m_Gui.ProgressBar(bar_id, value, {
                        .layout     = {.width = full, .height = Length::Px(6.0f)},
                        .box        = {.bg = bg_recessed, .corner_radius = {3, 3, 3, 3}},
                        .fill_color = accent,
                        .motion     = {.kind = gui::MotionKind::Linear, .duration = 0.0f},
                    });
                    m_Gui.BeginRow({.width = Length::Px(28.0f), .height = full, .align = gui::Align::Center, .justify = gui::Justify::End});
                    m_Gui.Label(std::format("{:.2f}", value), {.font_size = font_xs, .color = text_dim});
                    m_Gui.End();
                    m_Gui.End();
                }

                if (m_Gui.Button("reset_morphs", "Reset & Resume Script", make_ghost_btn(false, true, 28.0f))) {
                    StopScript(true);
                    m_Facial.Reset();
                    m_LastUserPrompt.clear();
                    m_SubtitleZh.clear();
#if !defined(__ANDROID__)
                    if (!m_LlmBridge.IsRunning() && !m_CsClient.IsEnabled()) StartScript();
#else
                    StartScript();
#endif
                }
            }
        }
        m_Gui.End();  // Right Inspector
        m_Gui.End();  // Main Row
    }

    m_Gui.End();  // Root Column
    m_Gui.EndFrame();

    m_Controls.clear();
    for (const auto& [id, control] : m_Gui.Controls())
        m_Controls.emplace(id, UiControl{.rect = control.rect, .enabled = control.enabled});
    if (const auto found = m_Controls.find("viewport"); found != m_Controls.end())
        m_Viewport = found->second.rect;
}

}  // namespace hitagi::examples::miku
