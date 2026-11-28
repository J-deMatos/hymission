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
