# MiniEngine UI System Architecture

> **Document status:** Architecture draft — decisions agreed with the project owner are marked **Approved**; design directions that still need technical review are marked **Proposed**; unresolved topics are listed at the end.
>
> **Scope:** UI Editor, UI Runtime, HUD, UI rendering, visual behavior, Lua integration, animation, Storyboard, and the shared Input System.
>
> **Target branch:** `feature/ui-editor-system`, created from `feature/audio-music-system`.
>
> **Important:** This document describes the intended architecture. It does not claim that the described systems or APIs have already been implemented.

## 1. Goals and principles

MiniEngine should gain a full interface authoring and runtime system, not merely a collection of hardcoded HUD drawing calls.

The system should support:

- Main menus, settings screens, pause menus, dialogs, inventories, HUDs, notifications, and in-world labels.
- A visual editor combining the freeform workflow of Figma/Photoshop with the hierarchy, containers, and behavior concepts of Unreal UMG.
- A reusable widget model with a hierarchy and customizable properties.
- Visual event/action graphs for common behavior and Lua scripts for advanced behavior.
- Screen navigation through a separate Storyboard editor.
- Timeline-based UI animations.
- A standalone UI Runtime that can operate with or without a loaded game scene.
- Keyboard, mouse, gamepad, and future touch input through a shared Input System.
- Physical-key bindings that do not depend on the active keyboard layout.
- A project format that is versioned and can be migrated as the engine evolves.

### 1.1 Approved top-level decisions

| Area | Decision | Status |
|---|---|---|
| Editor approach | Hybrid: freeform visual editor + structured widget/component tools | **Approved** |
| UI logic | Visual events/actions + Lua scripts | **Approved** |
| Runtime | Independent subsystem, not owned by a scene | **Approved** |
| UI documents | One screen per `.ui` document | **Approved** |
| Component instances | Copy-based; inserted instances become independent copies | **Approved** |
| HUD | Managed through a dedicated UI Layer, not treated as a special screen type | **Approved** |
| Input action organization | Hybrid centralized registry with system-owned groups/contexts | **Approved** |
| Input profiles | Project defaults plus user profiles and overrides | **Approved** |
| Input contexts | Multiple simultaneous contexts with priorities, blocking, and routing | **Approved** |
| Keyboard bindings | Physical key identity, independent of keyboard layout | **Approved** |
| Display spaces | Overlay, Camera, and World Space in the architecture | **Approved** |
| Display-space implementation | Implement sequentially, starting with Overlay | **Approved** |
| UI rendering model | Hybrid retained-mode tree with selective invalidation/caching and a shared paint pipeline | **Approved** |
| UI visual composition | Layer-based widget appearance, reusable styles, and per-widget overrides | **Approved** |
| UI font source | TTF/OTF font resources; no standalone bitmap-font authoring path | **Approved** |
| UI texture atlases | Both manually authored atlases and automatically packed atlases | **Approved** |
| UI resource loading | Asynchronous loading | **Approved** |
| UI resource lifetime | Automatic reference/dependency tracking; release when no longer referenced | **Approved** |
| UI document dependencies and preloading | Documents declare resource dependencies; runtime can preload them asynchronously into the shared cache before opening | **Approved** |
| Resource dependency graph | Recursive dependency traversal with cycle detection | **Approved** |
| Dependency declaration | Combined explicit document declarations and automatic dependency discovery | **Approved** |
| Preload groups | Named preload groups are supported | **Approved** |
| Preload priorities | Dynamic request priorities, merged across shared consumers | **Approved** |
| Storyboard preloading | Preload the next screen in the navigation flow | **Approved** |
| Preload cancellation | Cancel only when no remaining consumer needs the shared resource | **Approved** |

## 2. High-level architecture

The UI system is divided into two major parts:

1. **UI Editor** — authoring tools used inside the MiniEngine editor.
2. **UI Runtime** — loading, layout, rendering, input, animation, and behavior at runtime.

The editor and runtime should operate on the same logical UI document model. The editor should not invent a separate representation that must later be translated into an incompatible runtime format.

The UI Runtime is independent of scene lifetime. A game may load UI before a scene, replace a scene while keeping selected UI layers alive, or run UI-only flows such as a main menu.

### 2.1 Conceptual subsystem map

```text
MiniEngine
├── UI Editor
│   ├── Document / Screen Editor
│   ├── Canvas and Widget Hierarchy
│   ├── Inspector and Widget Library
│   ├── Storyboard Editor
│   ├── Event Graph Editor
│   └── Animation Timeline
│
├── UI Runtime (independent)
│   ├── Document Loader
│   ├── Widget Tree
│   ├── Layout and Coordinate System
│   ├── UI Layer Manager
│   ├── UI Renderer
│   ├── UI Resource Manager / Cache
│   ├── Input / Focus / Hit Testing
│   ├── Event and Script Runtime
│   └── Animation Runtime
│
└── Input System (shared engine subsystem)
    ├── Platform Input Backends
    ├── Input Normalization
    ├── Input Context Manager
    ├── Input Action Registry
    ├── Mapping Contexts
    └── Project and User Profiles
```

This is a logical decomposition, not a final C++ class or source-file layout. The exact boundaries should be aligned with the existing MiniEngine code after repository inspection.

## 3. UI documents and file organization

### 3.1 One screen per document — Approved

Each screen is stored in its own `.ui` file. Storyboards refer to these files rather than embedding the contents of multiple screens.

Illustrative project structure:

```text
Project/
└── UI/
    ├── Screens/
    │   ├── MainMenu.ui
    │   ├── Settings.ui
    │   ├── ServerBrowser.ui
    │   ├── PauseMenu.ui
    │   └── Inventory.ui
    ├── Components/
    │   ├── Buttons/
    │   ├── Windows/
    │   ├── Sliders/
    │   └── Notifications/
    ├── Storyboards/
    │   └── MainFlow.uistory
    ├── Animations/
    ├── Scripts/
    ├── Styles/
    ├── Fonts/
    ├── Textures/
    └── Atlases/
```

The directory names and extensions are proposed conventions, not yet frozen implementation requirements.

A `.ui` document represents one screen and its widget tree. A HUD can also be authored as a UI document, but its runtime placement and lifetime are controlled by a HUD/UI Layer configuration. This keeps the document model consistent while preserving the approved distinction between a screen and a runtime layer.

### 3.2 Versioning and migration

UI documents must carry a format version. The loader should be able to identify unsupported versions and, when migration support is implemented, upgrade older documents through explicit migration steps.

The format should be human-inspectable where practical, but the final serialization format and schema are still to be designed.

## 4. Widget model

### 4.1 Common base node

**Proposed:** all interface objects derive conceptually from a common `UINode` model.

Common data groups:

- Identity: stable ID, display name, widget type.
- Transform: position, size, rotation, scale.
- Appearance: opacity, visibility, tint.
- Layout: anchors, margins, alignment, layout participation.
- Hierarchy: parent, children, sibling order / Z-order.
- Behavior: event bindings and optional script references.
- Animation: animation bindings and animated properties.

The exact data representation and inheritance strategy (C++ inheritance, tagged data structures, or a hybrid) must be decided after inspecting the current engine architecture.

### 4.2 Widget types

Initial standard widget library should include:

- Text, Image, Panel, Button.
- Checkbox, Radio Button, Slider, Progress Bar.
- Scroll View, Dropdown, Input Field, Tabs, List.
- Tooltip, Color Picker, Numeric Input.
- Key Binding Selector.
- Generic containers and layout containers.

Game-oriented widgets should reuse the same base model:

- Health Bar, Armor Bar, Minimap.
- Inventory Slot / Grid, Weapon Selector, Crosshair.
- Damage Indicator, Quest Tracker, Notification Stack.
- Interaction Prompt, Character Preview.

For example, a Health Bar is a widget with additional data binding and presentation properties, not a separate rendering subsystem.

### 4.3 Widget hierarchy and containers

Users must be able to nest widgets, group elements, and use widgets as containers where appropriate. The editor should support selection, multi-selection, moving, resizing, rotating, alignment, distribution, grouping, locking, hiding, duplication, copy/paste, undo, and redo.

## 5. Reusable components — Copy model approved

The component library stores reusable templates. When a component is inserted into a screen, the editor creates an independent copy of its widget tree with new instance IDs and independent properties.

Changes to the source template do **not** automatically propagate to previously inserted copies.

The editor should support saving a selected widget or group as a new reusable template. Component nesting is desirable, provided that inserting a template produces a fully independent copied hierarchy.

This is intentionally different from linked component instances with live overrides.

## 6. Layout and coordinate system

The editor must support both freeform placement and structured layouts. Auto Layout must not be mandatory.

Proposed layout modes:

1. **Absolute** — freely positioned elements on the canvas.
2. **Anchors** — attachment to parent edges, corners, or center.
3. **Horizontal / Vertical** — ordered layout along one axis.
4. **Grid** — row/column-based layout.
5. **Auto Layout** — automatic sizing, spacing, and distribution.

Layout mode belongs to a parent/container. Nested containers may use different modes. For example, a settings window may use vertical layout, contain grid-based setting rows, and still include freely positioned decorative elements.

### 6.1 Virtual Canvas and responsive layout

**Approved direction:** support a virtual design resolution and adapt the UI to the actual viewport.

The coordinate system should account for:

- Virtual resolution and actual viewport dimensions.
- Aspect ratio.
- Anchors and margins.
- UI scale.
- Safe areas.
- Minimum and maximum element dimensions.
- Responsive layout containers and optional breakpoints.

The system should avoid blindly stretching every element when aspect ratio changes.

The exact pixel-to-unit convention, DPI policy, and anchor math remain to be specified.

## 7. Display spaces

**Approved:** the architecture supports three display spaces, implemented sequentially.

### 7.1 Screen Space — Overlay

Draws UI over the rendered frame. Intended for menus, HUD, settings, dialogs, and conventional game interface.

**Implementation priority: first.**

### 7.2 Screen Space — Camera

UI is associated with a selected camera or viewport. Useful for camera-specific overlays and multiple-view scenarios.

**Implementation priority: after Overlay.**

### 7.3 World Space

UI is placed in world coordinates and viewed through the game camera. Intended for NPC labels, world markers, health bars, and interaction prompts.

**Implementation priority: after Camera.**

All three modes should use the same logical widget types and behavior model. Differences belong in coordinate conversion, projection, viewport association, and rendering configuration rather than separate widget libraries.

### 7.4 Multiple viewports

The architecture should not assume a single viewport. Multiple independent UI viewports may later support split-screen, local multiplayer, multiple cameras, editor previews, and additional displays.

## 8. UI Layers and HUD

### 8.1 HUD is a layer — Approved

HUD is not a special widget and is not intrinsically a screen. It is a runtime UI Layer that can host UI documents and other interface content.

The UI Layer Manager should support multiple simultaneously active layers, with configurable ordering and input behavior.

Illustrative layer stack, from lower to higher:

1. World UI — labels and world interaction prompts.
2. HUD Layer — health, armor, crosshair, ammunition.
3. Notification Layer — quest updates and transient messages.
4. Window Layer — inventory, map, settings.
5. Modal Layer — confirmations, warnings, modal dialogs.
6. System Layer — loading and system-level messages.

This ordering is a starting convention, not a hardcoded requirement.

### 8.2 Layer properties

Proposed per-layer settings:

- Draw order / Z-order.
- Visibility and opacity.
- Input participation and input blocking.
- Whether lower layers receive unhandled input.
- Update/pause behavior.
- Show/hide transitions.
- Scaling and viewport association.

A modal window may block interaction with lower layers without destroying or unloading the HUD. UI Layers must also work in UI-only states where no game scene exists.

## 9. UI Editor

The editor combines freeform visual authoring with structured widget and component workflows.

Proposed workspace:

- **Left:** screen/document list, widget hierarchy, component library.
- **Center:** editable Canvas with selection and transform handles.
- **Right:** Inspector with widget properties and bindings.
- **Bottom:** switchable Storyboard, Event Graph, and Animation Timeline panels.
- **Top:** selection, transform, alignment, snapping, preview, and document tools.

Canvas capabilities:

- Pan and zoom.
- Select and multi-select.
- Move, resize, rotate.
- Guides, snapping, and configurable grid.
- Align and distribute.
- Group and ungroup.
- Lock and hide.
- Context menu.
- Undo and redo.
- Preview at multiple resolutions and aspect ratios.

The editor should support screen preview and, eventually, runtime preview without requiring manual reconstruction of the UI.

## 10. Storyboard and navigation

Storyboard is a separate visual tool for navigation between screen documents and high-level UI states.

It should represent:

- Screen/document nodes.
- Entry/start state.
- Transitions triggered by widget events or explicit actions.
- Conditional transitions.
- Parameters passed between screens.
- Transition animations.
- Error/fallback paths where appropriate.

Illustrative flow:

```text
Main Menu
   |
   | Play button clicked
   v
Mode Selection
   |
   +---- Multiplayer ----> Server Browser
   |
   +---- Training -------> Training Screen
```

Storyboard is responsible for screen flow. It should not replace the Event Graph, which handles local widget and component behavior.

## 11. Visual behavior and Lua

### 11.1 Combined approach — Approved

Common interactions should be possible without writing Lua. More complex behavior should remain extensible through Lua scripts.

The visual behavior system should support event/action nodes such as:

- OnClick, OnHover, OnFocus.
- OnValueChanged.
- Open / Close UI document.
- Show / Hide widget or layer.
- Set property.
- Play animation.
- Branch / condition.
- Delay.
- Call script function.

Lua integration should allow scripts to be associated with a screen, component, or widget. The actual Lua API is not yet defined; names used in future examples must be treated as proposals until implemented.

The visual graph and Lua runtime must have clear ownership and lifetime rules, including error reporting and safe handling of destroyed/unloaded widgets.

## 12. Animation system

A timeline-based animation editor is planned.

Proposed capabilities:

- Keyframes and tracks.
- Linear, ease, and Bezier interpolation.
- Loop and ping-pong playback.
- Delays and synchronized tracks.
- Animation events.
- Play, pause, stop, preview, and scrubbing.

Initially animatable properties should include:

- Position, size, rotation, scale.
- Opacity and tint/color.
- Border and other visual properties.
- Text-related properties where appropriate.

Animation assets may be stored separately from screen documents and referenced by them. The exact file format and runtime clock/update policy remain open.

## 13. Dialog and window behavior

The system should support modal and non-modal windows.

Proposed features:

- Background dimming.
- Input blocking.
- Z-order management.
- Optional movable windows.
- Close policies and auto-close.
- Result values such as Yes / No / Cancel.
- Show/hide animations.

Dialogs should be built from normal widgets and layers rather than hardcoded engine-specific windows.

## 14. Settings UI and engine data binding

Settings screens should use ordinary UI widgets connected to engine settings through a data-binding layer.

Planned categories:

- Controls — action bindings, device selection, profiles.
- Audio — master, music, environment, effects, and other available mixer channels.
- Graphics — resolution, fullscreen, VSync, FPS limit, shadows, lighting, SSAO, reflections, post-processing, anti-aliasing, and other implemented engine options.
- Interface — UI scale, language, font size, accessibility options.

These are intended categories; the available settings must reflect actual engine capabilities and must not expose controls for features that do not exist.

A graphics change that may make the display unusable should use an apply/confirm/revert flow with a timeout before committing the new setting.

Data binding identifiers such as `audio.music_volume` are illustrative only. A typed and validated binding registry still needs design.

## 15. UI Renderer

**Approved rendering model: Hybrid.** The UI Runtime uses a persistent widget tree (retained-mode foundation), while selectively rebuilding or updating render data for parts of the interface that have changed. This combines the predictable hierarchy and lifecycle of retained UI with efficient updates for dynamic content.

The renderer is a shared subsystem used by both the in-engine UI Editor and the game runtime. Widgets describe their visual state; they do not issue GPU commands directly.

### 15.1 Rendering pipeline

Conceptual pipeline:

```text
UI Document / Widget Tree
          |
          v
   Layout + Transform
          |
          v
  Visual State / Invalidation
          |
          v
     Paint Builder
          |
          v
   Paint Command List
          |
          v
  UI Renderer + Batching
          |
          v
 Graphics Backend / GPU
```

Responsibilities are separated as follows:

- **Widget tree:** owns persistent UI structure, properties, hierarchy, and behavior state.
- **Layout and transform:** calculates final widget geometry in the active coordinate/display space.
- **Invalidation:** marks layout, paint, text, or resource data dirty when relevant properties change.
- **Paint Builder:** converts the current visual state of dirty nodes into renderer-owned paint data/commands.
- **UI Renderer:** orders and batches compatible commands, applies clipping and render state, and submits work through the graphics backend.
- **Graphics backend:** performs the actual graphics API operations.

Dynamic values (for example, a changing health bar, timer, or text counter) should update only the affected render data where possible. They must not force an unconditional rebuild of the entire UI tree or all UI geometry.

### 15.2 Invalidation and caching

**Approved direction:** use selective invalidation and caching rather than either rebuilding everything every frame or assuming every widget is static.

The system should distinguish at least these kinds of changes:

- **Layout invalidation:** position, size, anchors, margins, text metrics, or child structure changes may require layout recalculation.
- **Paint invalidation:** color, opacity, border, visibility, or visual layer properties change without necessarily changing layout.
- **Text invalidation:** text content, font, size, shaping, or wrapping changes require text layout/glyph data refresh.
- **Resource invalidation:** texture, font, icon, or material availability/content changes require dependent render data to refresh.
- **Hierarchy invalidation:** insertion, removal, reparenting, or sibling-order changes affect relevant subtree layout and paint order.

Invalidation should propagate only as far as dependencies require. For example, changing a panel's background color should not automatically recompute the text layout of every child. Changing a container's dimensions may require its layout-managed descendants to be recalculated.

Cache lifetime, eviction, and exact dirty-region/subtree algorithms remain implementation decisions to validate against the existing renderer.

### 15.3 Paint commands, ordering, and batching

Widgets should emit renderer-neutral paint descriptions rather than direct GPU calls. The command representation should carry the data needed for geometry, texture/font/material references, opacity/blend state, clipping, and ordering.

The renderer should preserve deterministic visual order based on hierarchy, sibling order, explicit Z-order, and UI Layer order. It may batch adjacent compatible commands, but batching must never change the intended compositing order.

The exact command schema, buffer strategy, and compatibility rules for batching different materials are **Proposed** and require renderer integration research.

### 15.4 Layer-based visual composition — Approved

**Approved visual model: Layers.** A widget's appearance is composed from ordered visual layers rather than being restricted to a single fill color or texture.

A typical widget may use the following conceptual stack, back to front:

1. Background fill.
2. Background image.
3. Gradient overlay.
4. Border.
5. Shadow or glow treatment.
6. Main content (text, icon, child content).
7. Foreground decoration/overlay.

Not every widget needs every layer. The editor should allow supported layers to be enabled, disabled, reordered where meaningful, and configured independently. The model should support transparent/empty layers without requiring them to be rendered.

### 15.5 Styles and local overrides

Reusable **UI Styles** define shared appearance presets: colors, fills, borders, corner radii, typography, shadows, spacing-related visual defaults, and state variants (normal, hover, pressed, focused, disabled).

A widget may reference a style and apply local overrides to individual properties or visual layers. Overrides affect only that widget and do not mutate the shared style. This preserves consistency while allowing deliberate exceptions.

Style inheritance/composition and precedence rules (engine defaults, style values, widget overrides, runtime state) still need a precise specification.

### 15.6 UI Materials and effects

UI Materials represent rendering techniques, not merely collections of appearance values. Potential material/effect capabilities include standard textured UI, transparency, glow, background blur, and custom shader-based effects.

Styles and materials must remain separate concepts:
- A **Style** describes what visual values and states a widget should use.
- A **Material** describes how selected visual content is rendered.

The material/shader interface, batching compatibility, and interaction with the engine's existing rendering pipeline require technical investigation before implementation.

### 15.7 Text rendering

The UI Renderer must support TTF/OTF fonts, Unicode text (including Cyrillic), alignment, wrapping, line and letter spacing, clipping, dynamic text, and localization-ready content.

Text rendering should use a glyph cache/atlas strategy so frequently used glyphs are not regenerated unnecessarily. SDF/MSDF is a candidate for scalable UI text, but the final rasterization and atlas strategy must be selected after examining the engine's graphics backend and font dependencies.

### 15.8 Clipping, masks, and render effects

The renderer should provide rectangular clipping (scissor) as a baseline. Rounded or arbitrary masks may require stencil, mask textures, or another backend-supported approach.

Blur and glow may require additional render passes and should be treated as potentially expensive effects. The editor should expose only effects supported by the active renderer/backend and should make their performance implications understandable.

The precise mask model, render-pass scheduling, and effect limits remain **Open**.

## 16. UI Resources

### 16.1 Resource architecture

**Approved direction:** UI resources use the engine's existing resource infrastructure wherever practical (including VFS and existing texture-loading facilities), with a UI Resource Manager responsible for UI-specific references, dependencies, asynchronous requests, and lifetime tracking. This is not intended to become a second, disconnected engine-wide asset system.

UI documents and widget properties should refer to resources through stable resource identifiers/references rather than owning file handles or issuing low-level load/unload operations directly.

Conceptual responsibilities:

- **UI Resource Manager:** resolves UI resource references, tracks consumers/dependencies, coordinates asynchronous requests, and exposes resource state.
- **Resource Cache:** shares loaded resources across documents, widgets, and UI layers.
- **Asset Importer:** validates and prepares source assets in the editor/build pipeline.
- **Engine resource infrastructure:** provides VFS access, underlying texture/font data loading, GPU resource creation, and packaging.

The precise resource ID scheme, metadata format, and integration points with the existing engine loader remain subject to repository audit.

### 16.2 Resource categories

The UI resource system should account for:

- Textures and images.
- TTF/OTF font files and runtime font instances.
- Manually authored texture atlases.
- Automatically packed texture atlases and their metadata.
- UI Styles and UI Materials, including their referenced dependencies.

A resource may depend on other resources. For example, a style may reference a font and one or more textures; an atlas entry references its atlas texture; a material may reference textures or shader assets. Dependencies must be discoverable by the Resource Manager so they remain valid while a consumer needs them.

### 16.3 Textures and image presentation

The UI image pipeline should support, where appropriate:

- Standard image display.
- Tiling/repeated texture coordinates.
- Cropping and source-rectangle selection.
- Tint and opacity.
- Nine-Slice scaling for panels, frames, and resizable controls.
- Atlas-region references.

Texture import settings may include filtering, wrapping, color-space interpretation, compression, and mipmap generation where meaningful for the target UI usage. The final supported formats and exact settings should follow the engine's existing texture pipeline rather than duplicating it.

### 16.4 Fonts and glyph atlas — TTF/OTF approved

**Approved:** TTF/OTF are the font source formats. A separate user-authored bitmap-font asset workflow is not part of the planned UI font system.

The runtime font pipeline should support Unicode text, including Cyrillic, and should be designed for fallback fonts when a selected font does not contain a required glyph.

Glyph Atlas is an internal runtime/cache mechanism, not a replacement source-font format:

1. A UI document or style references a TTF/OTF font resource.
2. Text layout requests the glyphs needed for the current text.
3. Missing glyph representations are generated/rasterized by the font pipeline.
4. Glyph images are stored in a reusable atlas/cache.
5. Subsequent text using the same font configuration reuses cached glyph data.

Glyph cache keys must distinguish relevant font configuration, such as font face, size or rasterization mode, glyph identity, and any rendering parameters that affect the generated glyph. Cache eviction and atlas compaction policy remain open.

SDF/MSDF may be evaluated for scalable text, but the final glyph rasterization strategy must be chosen after inspecting the existing graphics backend and available font dependencies.

### 16.5 Texture atlases — manual and automatic modes approved

**Approved:** support both manually authored atlases and automatically generated atlases.

- **Manual atlas:** the author controls the atlas image and region metadata, allowing exact layout and predictable packing.
- **Automatic atlas:** the editor/build pipeline packs eligible source images into atlas pages and generates region metadata.

Atlas metadata should identify each region independently of its physical pixel location so that repacking does not require editing every widget reference. It should include the source rectangle and, where required, pivot/origin and Nine-Slice border metadata.

The importer must account for padding/extrusion between packed regions to reduce texture bleeding under filtering. Atlas page size limits, rotation during packing, grouping rules, and deterministic packing behavior remain technical decisions.

### 16.6 Asynchronous loading — Approved

**Approved:** UI resource requests use asynchronous loading.

A resource request should expose a stable handle/reference and a queryable state. Conceptual states:

- **Unrequested:** no load has been initiated.
- **Queued:** request accepted and waiting for work.
- **Loading:** source data is being read/decoded/prepared.
- **Ready:** resource is available for UI use.
- **Failed:** loading or preparation failed, with diagnostic information.

A widget must remain valid while its resource is pending. It should use a defined fallback representation (for example, a placeholder image or fallback font behavior) until the resource becomes ready. Completion should invalidate only the render/layout data that depends on the newly available resource.

Background work may perform file I/O and CPU-side decoding/preparation where safe. Operations that require graphics API or other thread-affine engine state must be finalized on the appropriate engine/render thread. The exact threading model and cancellation semantics require implementation-level review.

A failed resource must not silently leave stale or invalid GPU state. The editor and runtime should be able to report the resource identifier and the underlying failure reason.

### 16.7 Resource lifetime and dependency tracking — Approved

**Approved:** use automatic reference/dependency tracking for resource lifetime. Manual per-widget load/unload management is not the intended normal workflow.

When a document, widget, style, material, or other owner begins using a resource, the relevant reference/dependency is registered. When that owner is destroyed, unloaded, or changes its resource assignment, its old references are released.

The Resource Manager may unload a resource only when no active consumer or dependent resource still requires it. Shared resources therefore remain available while any open document or active UI layer uses them.

A pending asynchronous request must also be protected from premature destruction while it has active consumers. If all consumers release the resource before loading completes, the manager may cancel the work when safe or allow it to complete and discard/cache the result according to policy.

The exact implementation may use reference counting, dependency handles, or an equivalent ownership mechanism, but consumers should not need to coordinate manual unload calls. Explicit pinning as a separate user-facing lifetime mode is not part of the approved baseline.

### 16.8 Document-declared dependencies and preloading — Approved

**Approved:** a UI document may declare its resource dependencies independently of whether the document is currently open. The UI Runtime may request these dependencies to be loaded asynchronously before opening the document.

This separates resource declaration from resource activation:

- **Dependency declaration** describes which resources the document may need (directly or through widgets, styles, materials, and atlas regions).
- **Preloading** asks the Resource Manager to resolve and prepare those dependencies ahead of use.
- **Document opening** acquires the document's active resource references and begins normal layout, behavior, and rendering.
- **Document closing** releases active references according to the automatic reference/dependency lifetime model. A preload operation or another consumer may still keep a resource alive.

Preloaded resources are stored in the **shared UI Resource Cache**, not in a private cache owned by each document. This allows multiple documents and UI layers to reuse the same loaded font, texture, atlas, style dependency, or material dependency without duplicating the underlying resource.

To prevent naming collisions and accidental resource substitution, cache identity must be based on a canonical resource identity (for example, a project-qualified resource ID or resolved asset identity), plus any import/runtime variant that changes the actual resource representation. A short display name or a document-local alias must not be sufficient as a global cache key. Different resources with the same filename or local name must remain distinct; references to the same canonical resource and compatible variant should resolve to the same cache entry.

#### Dependency graph and declaration — Approved

**Approved:** dependency resolution uses a recursive graph. Starting from a UI document or preload group, the Resource Manager traverses direct dependencies and recursively discovers their dependencies, including dependencies of styles, materials, atlases, and other referenced resources.

Dependency declaration uses a **combined** model:

- **Explicit declarations:** a UI document may list resources or dependency roots that should be available for that document.
- **Automatic discovery:** the Resource Manager inspects known resource references (for example, widget image/font references, style dependencies, material textures, and atlas-region backing textures) and adds their dependencies to the graph.

The explicit list and automatically discovered references are combined into one resolved dependency graph. Repeated references to the same canonical resource are deduplicated. Traversal must track visited resource identities to avoid redundant work. Cycles must be detected and reported diagnostically; they must never cause unbounded recursion or repeated loading. The precise policy for whether a detected cycle invalidates the whole document or only the affected dependency chain remains an implementation detail to define.

#### Preload groups — Approved

**Approved:** the project may define named preload groups that collect UI documents and/or resource roots into one preload request. Example groups may include a main-menu group, a settings group, or a HUD group.

A preload group describes a set of resources to request; it does not become a permanent owner of those resources. The shared cache and automatic reference/dependency lifetime rules remain authoritative. Overlapping groups and documents must reuse the same canonical cache entries rather than duplicate resources or loads.

#### Dynamic request priorities — Approved

**Approved:** preload priority is dynamic and belongs to the active request/consumer, not intrinsically to the resource.

When multiple consumers request the same shared resource, their requests are coalesced. The effective work priority should reflect the highest urgency among the active consumers. If a high-priority consumer releases the resource while a lower-priority consumer still needs it, the effective priority may be reduced accordingly. Priority changes must not create duplicate cache entries or duplicate load operations.

The exact priority levels and scheduler policy remain implementation details. Conceptual classes may distinguish resources needed by the current screen, the next screen, optional content, and background work.

#### Storyboard preloading — Approved

**Approved:** Storyboard-driven preloading uses the **Next Screen** strategy. When the current screen's navigation flow identifies a next destination, the runtime may begin preloading that destination's dependency set before the transition/open operation.

This is not an instruction to preload every screen in the Storyboard. Branches should be handled according to the destination actually selected or otherwise resolved by the navigation flow. Cycles in the Storyboard must not trigger unbounded preloading; the strategy follows the next navigation step rather than recursively traversing the entire navigation graph.

#### Shared-resource cancellation — Approved

**Approved:** cancellation is consumer-aware and respects shared ownership. A pending load must not be cancelled while any active document, layer, preload request, or other registered consumer still requires that resource.

When one consumer releases a resource, the Resource Manager checks whether other consumers remain. If so, the shared request continues and the resource remains protected. If no consumers remain, the manager may cancel pending work when safe; alternatively, it may allow work already too far advanced to cancel to complete and then release/cache the result according to cache policy.

Preloading itself does not imply permanent ownership. A preload request that is abandoned releases its consumer claim; it must not invalidate another consumer's claim to the same shared resource.

### 16.9 Asset import and VFS integration

Source assets should be imported/prepared by editor-side tooling or the project build pipeline, not repeatedly converted at game startup.

The importer should:
- Validate supported source formats and report actionable errors.
- Store import settings and generated metadata.
- Detect changed source files/settings and rebuild only affected outputs.
- Generate automatic atlas pages and region metadata when requested.
- Preserve stable resource references when generated output locations or atlas packing change.
- Make prepared resources available through the existing VFS/package pipeline.

The exact intermediate/compiled resource formats and incremental build cache are **Proposed** until aligned with the current engine resource and VFS implementation.

## 17. Shared Input System

The Input System is an engine-wide subsystem used by UI and gameplay. UI must not implement a separate low-level keyboard/mouse system.

### 16.1 Input pipeline

```text
Hardware Devices
    |
    v
Platform Input Backend
    |
    v
Input Normalization
    |
    v
Input Context Manager
    |
    +---- UI widgets / focus / navigation
    +---- Gameplay actions
    +---- Lua and other engine systems
```

### 16.2 Separate physical input and text input

**Approved principle:** gameplay and key bindings use physical key identity, not the character produced by the current keyboard layout.

The architecture must distinguish:

- **Physical keyboard input:** physical key identity for gameplay and rebinding.
- **Text input:** Unicode/text events, including platform text composition/IME where supported.
- **Logical key information:** optional layout-dependent key meaning for display or shortcuts where explicitly needed.
- **Pointer input:** mouse position, buttons, wheel, and future pointer devices.
- **Device input:** gamepad buttons, axes, and other supported controls.

A key used for gameplay must continue to trigger the same action when the active keyboard layout changes. Text fields must still receive the character produced by the current layout.

### 16.3 Scan codes and portable physical key identity

A platform scan code is not by itself a universal cross-platform identifier. The intended design is to normalize platform events into a stable engine-level physical key identity.

The normalized identity should preserve enough information to distinguish keys that may share a base code, including extended-key information where relevant. A USB HID usage or equivalent canonical physical-key identifier is a candidate for the portable identity; native scan codes should be retained as platform-specific metadata.

For example, on a typical Windows keyboard mapping, the physical E key is associated with scan code decimal 18 (0x12). That example must not be interpreted as a guarantee that the same numeric scan code is valid on every platform or backend.

The key-binding UI should display a human-readable key name, but save the physical identity. Display names may be localized or layout-aware without changing the binding.

### 16.4 Input Actions and Mapping Contexts

Gameplay and widgets should respond to named actions rather than checking raw keys directly.

Illustrative actions:

- MoveForward, MoveBackward, MoveLeft, MoveRight.
- Fire, Reload, Interact.
- OpenInventory, OpenMap.
- UI_Confirm, UI_Cancel, UI_Navigate, UI_Submit.

**Approved organization:** a hybrid registry.

- A centralized action registry provides stable action identities and discoverability.
- Individual systems can declare and own action groups and relevant contexts.
- Mapping contexts associate actions with physical keys, mouse controls, gamepad buttons, or axes.
- The same action may have different mappings in different modes.

An action such as `Interact` can be declared once and mapped differently for on-foot, vehicle, or editor contexts.

### 16.5 Input Contexts

Multiple input contexts may coexist. Contexts can have priorities and participate in routing.

Required conceptual operations:

- Push and Pop.
- Enable and Disable.
- Priority changes.
- Consume an event.
- Block lower contexts.
- Allow unhandled events to propagate.

Illustrative priority order:

| Context | Example priority | Purpose |
|---|---:|---|
| Modal UI | 1000 | Confirmation dialog |
| Text Input | 900 | Text field focus |
| Menu UI | 800 | Menus and settings |
| Inventory | 700 | Inventory interaction |
| Gameplay | 100 | Character control |
| Debug | 50 | Debug shortcuts |

These values are illustrative. Exact propagation semantics and whether priority is strictly stack-based or priority-based must be specified in the Input System design.

The intended routing principle is that the highest relevant context gets the first opportunity to process input. Modal contexts can prevent lower contexts from receiving events. If UI does not consume an event, it may reach gameplay when permitted by context policy.

### 16.6 Devices and rebinding

The architecture should support multiple device classes:

- Keyboard and mouse.
- Gamepad.
- Future touch input.
- Multiple devices and device hot-plugging.

A player may move between keyboard/mouse and gamepad during a session. The system should detect device activity and allow UI prompts to reflect the active device.

Rebinding should support:

- Multiple bindings per action.
- Alternative bindings.
- Modifier combinations (Ctrl, Shift, Alt).
- Press, hold, and repeat behavior.
- Analog axes and thresholds.
- Conflict detection and resolution.
- Reset to defaults.

### 16.7 Project and user profiles — Approved

Two levels of profiles are required:

1. **Project defaults:** standard actions, mappings, and named profiles supplied by the game/project.
2. **User profiles:** player-created profiles and overrides of project defaults.

The runtime should resolve the effective mapping from project defaults plus user-selected profile/overrides. The precise merge, fallback, and serialization rules remain to be designed.

### 16.8 Input contexts are not the same as mapping contexts

The design should keep these concepts distinct:

- An **Input Context** controls which systems can receive/process events and with what priority/blocking policy.
- An **Input Mapping Context** defines how physical device inputs map to named actions.

They may be activated together, but they solve different problems.

## 18. UI and Input integration

The UI Runtime should use the shared Input System for pointer, keyboard, gamepad navigation, and focus.

The UI layer/widget system should provide:

- Hit testing and pointer routing.
- Focus management.
- Keyboard/gamepad navigation.
- Event consumption and propagation.
- Modal input blocking.
- Text-entry mode that does not confuse text characters with physical gameplay bindings.

The exact focus navigation model (automatic spatial navigation, explicit navigation links, or both) remains open.

## 19. Implementation sequence

The following is a proposed order. It is not a claim that any phase has been implemented.

### Phase 0 — Repository and architecture audit

- Inspect existing editor, renderer, scene, Lua, input, and resource/VFS code.
- Identify reusable engine infrastructure and constraints.
- Refine this document with concrete module boundaries and file formats.

### Phase 1 — Runtime foundation

- UI document model and loader.
- Widget tree and lifecycle.
- Basic layout and coordinate system.
- UI Layer Manager.
- UI Resource Manager foundation, document-declared dependency graph, and resource reference model.
- Asynchronous texture/font requests, shared-cache deduplication, and pending/ready/failed states.
- Recursive dependency-graph resolution with cycle detection and combined explicit/automatic dependency discovery.
- Named preload groups and dynamic, consumer-merged request priorities.
- Storyboard next-screen preloading with consumer-aware shared-resource cancellation.
- Document dependency preloading before screen opening.
- Runtime TTF/OTF font loading and glyph cache/atlas foundation.
- Overlay rendering and basic hit testing.

### Phase 2 — First editor

- Screen/document list.
- Widget hierarchy.
- Canvas selection and transforms.
- Inspector.
- Basic widget library.
- UI asset import settings and manual/automatic atlas authoring workflow.
- Save/load and undo/redo.

### Phase 3 — Input foundation and UI integration

- Physical key normalization.
- Input Action registry and mapping contexts.
- Input Context Manager.
- Keyboard/mouse navigation and focus.
- Text input separation.
- Rebinding widget and project/user profiles.

### Phase 4 — UI controls and layers

- Common interactive widgets.
- Modal and non-modal windows.
- Notification and HUD layers.
- Settings data binding.

### Phase 5 — Storyboard and behavior

- Screen navigation graph.
- Visual event/action graph.
- Lua script integration.

### Phase 6 — Animation and rendering expansion

- Timeline and keyframes.
- Transitions.
- UI materials, clipping, masks, and additional effects.

### Phase 7 — Additional display spaces and viewports

- Camera Space.
- World Space.
- Multiple viewports and split-screen considerations.

This sequence can change after the repository audit reveals dependencies or opportunities for reuse.

## 20. Open design questions

The following are intentionally not treated as approved decisions yet:

1. Exact serialized schema and format for `.ui`, Storyboard, animations, and styles.
2. Whether UI documents use JSON, a custom text format, or another serialization.
3. Concrete C++ module/class boundaries and source-file organization.
4. Exact layout unit convention, DPI scaling, and anchor calculations.
5. Widget lifecycle and ownership when documents/layers are loaded and unloaded.
6. Focus navigation rules for keyboard and gamepad.
7. Event propagation semantics, including capture/bubble phases.
8. Lua API, script lifecycle, and error isolation.
9. Animation clock, time scaling, and behavior while a layer is paused.
10. Exact paint command schema, invalidation dependencies, cache lifetime/eviction, and UI Renderer integration with the current graphics pipeline and material system.
11. Data-binding type system, validation, and persistence.
12. Input profile inheritance/override merge rules and conflict policy.
13. Platform-specific physical-key normalization and backend support.
14. Accessibility, localization, and responsive breakpoints.
15. Exact UI resource ID/metadata schema, async threading details, open-while-loading policy, cache eviction, glyph-atlas strategy, atlas packing rules, and compiled asset/VFS packaging formats. The dependency graph, declaration model, preload groups, dynamic priorities, next-screen Storyboard preloading, and shared-resource cancellation principles are approved.

## 21. Change control for this document

When a new architectural decision is made:

1. Add it to the relevant section.
2. Mark it **Approved** only after explicit agreement.
3. Keep unconfirmed ideas marked **Proposed**.
4. Move resolved open questions out of the open-question list.
5. Update the implementation sequence if dependencies change.

This document is the current architectural reference for the UI Editor, UI Runtime, HUD, and shared Input System work in MiniEngine.
