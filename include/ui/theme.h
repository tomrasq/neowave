#ifndef NW_UI_THEME_H
#define NW_UI_THEME_H

#include "render/renderer.h"

namespace nw {

inline Color c255(int r, int g, int b, int a = 255) {
    return rgba(static_cast<float>(r) / 255.0f,
                static_cast<float>(g) / 255.0f,
                static_cast<float>(b) / 255.0f,
                static_cast<float>(a) / 255.0f);
}

/* Original Neowave palette, ported from include/core/config.h. */
inline const Color kThemeBgWindow      = c255(189, 195, 218);
inline const Color kThemeBgBase        = c255(189, 195, 218);
inline const Color kThemeBgLight       = c255(223, 228, 240);
inline const Color kThemeBgMedium      = c255(162, 169, 190);
inline const Color kThemeBgBorder      = c255(142, 149, 170);
inline const Color kThemeBgDark        = c255(54, 60, 80, 235);
/* Meter column panel and trough. The panel is a little lighter and more
 * translucent; the trough stays just dark enough to separate the two. */
inline const Color kThemeMeterPanel    = c255(113, 124, 158, 163);
inline const Color kThemeMeterTrough   = c255(54, 60, 80, 255);
inline const Color kThemeMeterClipIdle = c255(54, 60, 80, 255);
inline const Color kThemeMeterText     = c255(18, 20, 30);
/* Toast: the dark meter-trough colour at 80% opacity. */
inline const Color kThemeToastBg      = c255(54, 60, 80, 204);

inline const Color kThemeText          = c255(30, 33, 46);
inline const Color kThemeTextDim       = c255(96, 102, 122);
inline const Color kThemeTextLight     = c255(235, 244, 255);

inline const Color kThemeAccent        = c255(255, 120, 106);
inline const Color kThemeAccentLight   = c255(255, 174, 160);
inline const Color kThemeAccentGreen   = c255(98, 236, 134);
inline const Color kThemeSoloActive    = c255(120, 232, 156);
inline const Color kThemeMuteActive    = c255(255, 205, 120);
inline const Color kThemeAccentBlue    = c255(120, 175, 235);
inline const Color kThemeAccentRed     = c255(242, 56, 68);

inline const Color kThemeButton        = c255(225, 230, 242);
inline const Color kThemeButtonLight   = c255(239, 242, 249);
inline const Color kThemeButtonActive  = c255(246, 249, 255);
inline const Color kThemeDropdownBg    = kThemeButton;
inline const Color kThemeDropdownHover = c255(205, 213, 233);
inline const Color kThemeDropdownFocus = c255(188, 198, 226);
/* Transport clock: button-like light face, 80% opaque, with a slightly
 * lighter dark readout so the smaller monospace digits stay legible. */
inline const Color kThemeClockBg       = c255(220, 225, 240, 204);
inline const Color kThemeClockText     = c255(58, 64, 82);
inline const Color kThemeClockPlay     = c255(24, 128, 66);
/* Faint fill for the FX rack's chain, parameters and plugin regions. */
inline const Color kThemeFxRegion      = c255(235, 239, 248, 100);

inline const Color kThemeLane          = c255(136, 148, 180, 60);
inline const Color kThemeGridMeasure   = c255(128, 139, 166);
inline const Color kThemeGridBeat      = c255(172, 181, 204);
inline const Color kThemeClip          = c255(138, 161, 202, 235);
inline const Color kThemeClipSelected  = c255(98, 126, 182, 240);
/* Live-style clips have no explicit grab widget, just a quiet 1px outline. */
inline const Color kThemeClipBorder    = c255(96, 118, 162, 255);
inline const Color kThemeClipBorderSelected = c255(61, 89, 149, 255);
inline const Color kThemeSliderThumb   = c255(54, 64, 90);
inline const Color kThemeSliderFill    = c255(54, 132, 235, 150);
inline const Color kThemeShadow        = c255(30, 33, 44, 70);
inline const Color kThemeBackdrop      = c255(40, 42, 54, 140);
inline const Color kThemeWaveform      = c255(44, 54, 78, 235);
inline const Color kThemeNeedle        = c255(220, 60, 76);
inline const Color kThemeLoopShade     = c255(54, 132, 235, 56);
inline const Color kThemeSelectionFill = c255(54, 132, 235, 48);
inline const Color kThemeSelectionLine = c255(54, 132, 235, 230);

/* Original layout constants. */
constexpr float kTransportHeight = 60.0f;
constexpr float kTimelineHeight = 40.0f;
constexpr float kTrackHeight = 148.0f;
constexpr float kTrackCollapsedHeight = 76.0f;
constexpr float kTrackSpacing = 4.0f;
constexpr float kTrackControlSliderHeight = 8.0f;
constexpr float kMasterStripHeight = 88.0f;
constexpr float kMasterStripMargin = 4.0f;
constexpr float kHScrollbarHeight = 14.0f;
constexpr float kHScrollbarMargin = 4.0f;
constexpr float kSidebarWidth = 260.0f;
constexpr float kFileBrowserWidth = 300.0f;
constexpr float kBasePixelsPerSecond = 200.0f;
constexpr float kMasterMeterWidth = 64.0f;
constexpr float kTrackSidebarInset = 12.0f;
constexpr float kTrackHeaderTopOffset = 8.0f;
constexpr float kTrackHeaderButtonSize = 22.0f;
constexpr float kTrackDeleteButtonSize = kTrackHeaderButtonSize;
constexpr float kTrackCollapseInset = 16.0f;
constexpr float kTrackInputTopOffset = 44.0f;
constexpr float kTrackSliderLabelGap = 8.0f;
constexpr float kTrackPanBottomOffset = 56.0f;
constexpr float kTrackVolBottomOffset = 34.0f;
constexpr int kUiCornerRadius = 1;

} // namespace nw

#endif
