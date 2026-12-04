# Widescreen: study (2026-11-27)

Question: can the game get a real widescreen view (more to the sides, "Hor+") without changing maxpayne.exe, and
keep 4:3 where it is better (menus, graphic novels, cutscenes)?

## How the engine builds its view (e2mfc)

- `P_Camera::setFOV` (0x10013a50) stores a horizontal field of view at camera +0x110 (clamped below pi).
- `P_Camera::validate` (0x10014d60), run when the camera is dirty (+0xe0 bit 6):
  `+0x200 = tan(fov / 2)` (horizontal), `+0x204 = +0x200 x (rect height / rect width)`, the rect (+0x1c4..+0x1d0)
  being in a virtual 640 x 480 screen (prepare and getViewPlaneRay use 1/320 and 1/240). So the view is 4:3
  whatever the resolution, and the picture is stretched to the screen.
- `P_Camera::prepare` (0x10014db0): projection (+0x114) `_11 = 1 / +0x200`, `_22 = 1 / +0x204`; the view-volume
  planes come from `getViewPlaneRay` (0x100149d0), which scales the virtual screen by the same +0x200 / +0x204.
- So the culling and the projection have one source: widening +0x200 alone (k x tan) widens both consistently,
  the vertical view stays (Hor+). For 16:9, k = (16/9) / (4/3) = 1.333 (70 degrees -> about 86).
- The exe calls setFOV, setViewport, setSubViewport, setFront / BackPlane, prepare and P_Scene::render; it does not
  compute the projection itself.

Way to do it without touching files: the DX11 driver redirects `P_Camera::validate` in memory (a jump at
0x10014d60 to its own version: same code, +0x200 multiplied by k) and marks the cameras dirty when k changes.

## What the frames contain (driver, E2_D3D11_FRAMESTATS=1)

Menu, tutorial (intro with cinema bars, play), ESC menu:
- No pre-transformed (XYZRHW) draw at all: menus, HUD and text are 3D draws through the T&L path, each kind with
  its own camera. Seen: a menu camera (fov 1.222, 16 draws); an overlay camera (fov 1.309, 7-9 draws, full
  screen: HUD / text); the game camera (fov 1.222) plus portal sub-views (small viewports with a scaled
  projection, 100+ draws: the engine narrows the view to each portal).
- Rectangle clears happen in every gameplay frame (1-3), not only with the cinema bars.

Consequences:
- A global Hor+ (every camera) is consistent: things placed for the 4:3 frustum (HUD, text, menu items, graphic
  novel panels) land in a centred 4:3 area at their right proportions, the world gets wider. No 2D / 3D split is
  needed.
- Menus: the mouse is mapped to the 640 x 480 virtual screen over the whole width, while the items would sit in
  the centre: clicks would miss. Menus need k = 1 (and the 4:3 bars): detectable (no portal sub-views, a single
  camera) - to confirm with the menu's own camera / scene.
- Cutscenes with cinema bars: the clears alone do not identify them (gameplay clears too); the bars' shape
  (full-width strips at the top and bottom) has to be checked on a real cutscene.
- Switching k changes the picture's width at once; a few frames of hysteresis avoid flicker.

## Prototype (2026-11-27): EXPERIMENTAL, e2_d3d11.ini [Display] Widescreen=0 / 1 / 2

- `src/e2_d3d11_driver/widescreen.h`: at DRV_init the driver checks the first 13 bytes of P_Camera::validate in
  memory and puts a jump to its copy there (once; DRV_init runs several times); the copy multiplies +0x200 by k.
  The cameras are validated every frame (2-12 calls per frame), so a new k applies at once.
- k = frame aspect / (4/3) for every camera (1.333 at 2560 x 1440). The frame is then stretched to the screen
  (no KeepAspect bars).
- Seen in captures: main menu = the 4:3 picture centred (its background is a 4:3 panel), the game's cursor drawn
  with the same projection, so it stays on the items (the item under it highlights); gameplay = full 16:9, HUD and
  tutorial text inside the centred 4:3 area, no missing geometry at the edges; an in-engine cutscene (cinema
  bars) correct in 16:9.
- Widescreen=1: a frame with full-width clears at the top (bottom < 1/4 of the height) and at the bottom (top >
  3/4) is a cutscene: k = 1 and the KeepAspect bars, after 10 frames in a row. The rule matches the logged tutorial
  intro (0,0-2560,180 and 0,1260-2560,1440) and no gameplay frame; not yet seen switching in a run.
  Widescreen=2: cutscenes wide too.
- User test 1: models vanished, mostly behind corners. Cause: the exe has its own inline copy of validate for its
  portal system (rooms seen through openings), from its camera object's FOV (+0x242) and rect (+0x2f6..+0x302):
  0x67a102 builds the root portal frustum (globals 0x8b4608..0x8b4618), 0x67ae8f maps each visible portal to a
  sub-viewport (setSubViewport). Still 4:3, so rooms behind openings at the sides were dropped. Fix: two stubs in
  memory (the exe file unchanged; fixed base 0x400000, no relocations), bytes checked first:
  0x67a145 (after tanY) multiplies tanX by k, 0x67aec0 (after tanY) multiplies the tanX left on the FPU stack by k.
  Log: "exe portal view redirected, portal sub-views redirected". The exe's two other fptan sites (0x44d3f2,
  0x647edc) are an angle and a cone in degrees, not the view.
- User test 2 (2026-11-28): the models stay visible at the corners ("perfetto").
- User test 3: full-screen overlays stayed 4:3 (the fade before cutscenes darkened only the centre, the
  painkiller's white flash missed the sides, the security-monitor "REC" frame left the 3D view visible at the
  sides). Fix (tnl_render.h, before drawFFP): for draws of the overlay camera (FOV 75 degrees) the driver projects
  the vertices on the CPU; a draw that spans the whole 4:3 width (NDC beyond +-0.97/k) gets its projection's x
  column multiplied by k, i.e. stretched to the whole screen. Narrower HUD items and texts are unchanged. The
  monitor frame is stretched horizontally (it is a full-screen layer). User: fades and painkiller flash fixed, the
  sniper scope's mask not (it comes in pieces, none as wide as the 4:3 area).
- Second version: FFPConst.edgeX, in vs_ffp vertices with |x/w| >= 0.99/k go to x = +-w (the screen edge), inner
  vertices stay (the scope's circle, frames unchanged). User: scope fixed, but the health figure (a quad whose
  side lies on the 4:3 border) was stretched too. Third version: edgeX only for draws whose vertices span the
  whole screen height (NDC y beyond +-0.97, computed on the CPU): full-screen layers do, HUD items do not.
  User: scope sides still uncovered (its side pieces are not full height). Fourth version: tall draws (NDC height
  >= 0.9) or draws touching both 4:3 borders (the scope's top / bottom strips; the corners were left uncovered
  without this). The health figure (one border, ~0.4 high) stays. User: corners still uncovered.
- Logged with `[Debug] OverlayLog=1` (logging only, no effect on the picture; since 2026-11-29 no longer in the
  shipped ini, add it by hand when needed; e2_d3d11.ini; an environment variable does not reach the game when Steam
  relaunches it): each side of the scope mask is 4 quads, x -0.750..-0.516 with y 0.917..1.000 / 0..0.917 /
  -0.917..0 / -1.000..-0.917; the corner quads are 0.08 high and reach the screen's top / bottom exactly. The
  health figure: x -0.744..-0.639, y -0.992..-0.617. Text rows: x -0.750..0.743. Fifth rule: extended when tall
  (height >= 0.9), or beyond both 4:3 borders (0.999/k, text rows stay), or touching a 4:3 border and reaching the
  screen's top / bottom (|y| >= 0.999: the corner quads; the health figure stops at 0.992).
- 2026-11-29 (user screenshot): the console's prompt '>' sits on the 4:3 left border at the screen's bottom and was
  stretched to the screen edge by the third clause. That clause now also needs a width of at least 0.1 NDC (the
  scope's corner quads are 0.234 wide, a glyph about a tenth of that).
- First attempt, dropped: telling gameplay from menus by cameras / sub-views (the menu has 2 cameras, open areas
  have no portal sub-views) flickered; and it is not needed.
- Not checked: graphic novel pages, loading screens, the ESC menu's mouse, bullet-time / sniper zoom effects,
  very wide monitors (21:9 -> k = 1.78).

## Next (prototype, original plan)

1. Driver option `[Display] Widescreen=1` (OPTIONAL): detour validate with k from the back buffer's aspect,
   KeepAspect off in widescreen frames.
2. Mode per frame: menu (k = 1, bars), gameplay (k), cutscene (k = 1 if the user prefers 4:3 there).
3. Check: HUD placement, menus, graphic novels, aiming, portals at the screen edges.
