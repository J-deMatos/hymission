# Smoke, shrink and timing options for off-screen previews

Previews of workspaces that are not on screen (offscreen_animation = "fade")
used a fixed 0.9 shrink and the overview a fixed 180/140 ms open/close. New
options, all defaulting to the old behaviour: offscreen_fade_scale and
offscreen_fade_drift (fadeInPlaceRect in overview_logic, unit-tested; drift
goes toward the picked window when closing, else the monitor centre),
open_duration_ms and close_duration_ms, and offscreen_animation = "smoke" with
smoke_rise, smoke_turbulence, smoke_density and smoke_grain.

Smoke reuses the Stage edge approach: each draw of a fading preview goes into a
transparent monitor-sized scratch layer within the current pass, and a shader
(smoke_shader.hpp) composites it. Spots dissolve in fractal-noise order (top a
little first), grey, streak and drift up with a swirl, under a haze that peaks
mid-animation. smokeDissolveProgress takes the cube root of 1 - openness to undo
the cubic easing, so the smoke advances evenly. Border and shadow keep their
plain fade (managedPreviewAlphaFor's offscreenFade flag). The shared GL state
guard and shader compile moved to gl_state.hpp.

Dead ends. Smoking only CSurfacePassElement in the renderer draw hook showed the
haze but never the dissolve: a GL readback showed the window still drawn into
the output framebuffer. Cause: the scratch layer was cleared with fb->bind()
inside a raw GLState guard, whose destructor rebinds the old framebuffer behind
the renderer's binding cache; the following bindFB(scratch) was then skipped.
Clearing after bindFB, without raw rebinding, fixed it. (StageEdgeEffect::draw
clears the same way and may have the same problem; not investigated.)
Hyprland 0.57 may also draw a window through CTransformedWindowPassElement into
a window-sized work buffer; smoke then wraps that element in output coordinates
and its nested surfaces only drop the fade alpha. With this config no
transformed-window elements were seen, so that path is untested.

Validation: CMake build and all 18 CTest suites. Nested Hyprland 0.57.2 (private
config, headless 1600x900 output, five terminals on visible and hidden
workspaces) with grim frames: smoke dissolve on close and condensing on open,
fade with scale 0.6 and drift 0.3, and slide unchanged; overview ends inactive.
Not yet seen on the live session.

Follow-up (same day): the 1-px border, the overview shadow and the window title
of a smoking preview kept their eased fade, so they lingered after the window
had dissolved. They are now drawn through the window's own smoke layer (same
rect and seed) at full opacity: rendererDrawElementHook maps CBorderPassElement
(m_data.window), OverviewShadowPassElement (new owner) and
OverviewTitlePassElement to their window; managedPreviewAlphaFor skips the fade
for the window whose layer is being drawn; the title uses progress 1 inside its
layer. The scratch sample area grew by 64 px for the title above the preview.
Native CShadowPassElement/CInnerGlowPassElement are not matched (owningWindow()
is protected; previews use OverviewShadowPassElement and the glow is off here).
Nested check with 1-px borders, shadows and titles: titles break up first with
the window's top edge; no outline or shadow remains. CTest 18/18.

Follow-up (trackpad): smoke progress was cbrt(1 - openness), which undoes the
cubic easing of automatic animations but is wrong for a swipe, where openness
follows the fingers: halfway through a swipe the windows were about 80%
dissolved, and the smoke jumped when the release animation took over.
smokeProgress() now uses 1 - openness during a swipe and, for an animation,
interpolates linearly in time from its start openness to its end
(smokeDissolveProgress(from, to, timeProgress), unit-tested); a release
animation starts from the openness the swipe left, so there is no jump.
Swipe open/close already use the same in-place endpoints as click open/close
(prepareGestureCloseExitGeometry -> applyOffscreenExitAnimationEndpoints).
Dead end: injected swipes in the nested session never reached Hyprland's
gesture matcher, neither through the tiles test plugin's trackpad() (device
signal) nor through a direct g_pInputManager->onSwipe* variant, with the
gesture registered after config reloads and with MOD2; raw swipe events did
reach the event bus. Not pursued further; the swipe path is unverified in a
compositor and needs a check on a real touchpad.

Picked-window options (same day), all defaulting to the old behaviour and all
following a closing swipe: pick_easing ("in" = shared curve, "out", "spring"
easeOutBack with pick_overshoot solved for its peak; pickTravel, unit-tested;
lerpRectUnclamped lets the overshoot pass the desktop rect), pick_lift (shadow
range x(1+1.5L), offset +14L px, colour alpha x(1+0.8L), L = lift x
midTripBump), preview_opaque_fade (preview_opaque blends from/to the real
active-channel opacity with openness), close_others_dim (other on-screen
windows shrink by up to 8% and dim by up to 60% of dim x midTripBump of the
linear close progress) and window_title_exit = "rise" (titles drift up 28 px
and are gone a third of the way through). closingPickedWindow() is the
confirmed exit focus while closing and resolveGestureCloseFocus() during a
closing swipe. Nested check, 3 s close: new options vs defaults land on the
same final frame; picked window glides in early, titles gone by a third, the
other window dims and becomes see-through, then lands normal. CTest 18/18.

Performance (same day; the user found it laggy on 2880x1800 at 120 Hz, Intel
Arc 140T). Nested 2880x1800, 14 hidden windows, 2 s close, each smoke pass
timed with glFinish fences (includes sync overhead): before, ~16.5 passes per
frame at 0.95 ms = ~15.6 ms of GPU per frame. A trivial shader gave 0.27 ms
per pass, so the procedural fractal noise (~130 hashes per pixel) dominated.
Changes: the noise comes from a 256x256 tileable RGBA texture of four
4-octave value-noise fields generated once in ensureShader (unit 2; GLState now
saves three texture units); two inverse-motion iterations instead of three;
the haze noise is only sampled inside its mask; the reach shrank (side
0.4 turbulence, up rise + 0.2 turbulence) with calmer sideways swirl; and the
outline, overview shadow and title are no longer smoked (one pass per window)
but fade out within the first 40% of the dissolve. After: ~15 passes per frame
at 0.36 ms = ~5.4 ms per frame. Visual check: all 14 windows dissolve and rise,
no outline or title left behind. If still too slow, the next step is batching
all smoking windows into one scratch layer per frame (two framebuffer
switches per frame instead of two per window).
