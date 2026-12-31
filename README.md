# Timefall

Timefall is a work-in-progress 2D/3D game engine with an editor and C# scripting, originally inspired by [The Cherno's Game Engine Series](https://www.youtube.com/playlist?list=PLlrATfBNZ98dC-V-N3m0Go4deliWHPFwT) and now developed well beyond it. The goal is a Windows-first engine with AAA-grade rendering quality and performance, an editor workflow comparable to commercial tools, and a scripted gameplay layer in C#.

## Current Status

Timefall has grown from a bare-bones 2D renderer into a Vulkan 1.4 forward PBR renderer with shadows, IBL and golden-image regression tests, an entity-component scene system, C# scripting, 2D physics, an asset pipeline, and an in-editor profiler. The renderer moved from OpenGL to Vulkan in August and September 2026; the last OpenGL version is commit [`ab4aa35`](../../tree/ab4aa35b7ad5946150e01ee2487ad33624b1b8dc).

### Renderer (Vulkan 1.4)

- **RHI:** backend-agnostic `RenderDevice`, `CommandList`, `GpuBuffer`, `Texture`, `RenderTarget` and `GraphicsPipeline` in `Timefall/RHI`, with the Vulkan implementation in `Platform/Vulkan`.
- **Frame model:** frames in flight on a frame ring with a rising frame value; deferred destruction and GPU readback both retire on that clock.
- **Memory:** VMA for buffers and textures, a per-frame bump allocator for streaming data, a staging ring for uploads, GPU mip generation, per-subresource image layout tracking.
- **Binding model:** one shared pipeline layout prefix (per-frame uniforms, per-pass uniforms, bindless textures and cube arrays), fixed sampler slots including a comparison sampler, push constants and buffer device addresses for per-draw data.
- **Shaders:** Slang compiled to SPIR-V with reflection, pipelines built from reflection, a content-hashed SPIR-V cache, hot reload, and shader validation during the MSBuild pass.
- **Lighting:** metallic-roughness Cook-Torrance PBR (GGX/Smith/Schlick) with energy compensation and geometric specular anti-aliasing; an RGBA16F HDR target resolved with Reinhard, Hable, ACES, AgX or Khronos PBR Neutral; GPU-baked IBL (skybox, irradiance and prefiltered cubes) cached in `.tfenv` files.
- **Shadows:** cascaded sun shadows in one multiview pass, a spot shadow atlas, a point shadow cube array, each with hard or PCSS filtering using hardware comparison taps.
- **2D:** batched quads, circles, lines and MSDF text on bindless textures, alongside the 3D path.

### Regression testing

`Timefall-Editor --regression` renders a test case (scene, resolution, warm-up and timing frames), reads the frame back, compares it with a committed golden image (per-pixel threshold, maximum differing fraction, PSNR, a diff image) and checks renderer counters such as draw calls and triangles. It exits with a status code. Sponza is the first case.

### Scene & ECS

An entt-based ECS with a scene graph (parent/child transform hierarchy). Native components include transforms, sprite/circle renderers, MSDF text, meshes with materials, lights (directional/point/spot), sky lights, cameras, 2D physics bodies and colliders, and script components — plus user-defined components authored in C#.

### Scripting

C# gameplay scripting (`Timefall-ScriptCore`, .NET 9) hosted in-process via `hostfxr`, with assembly hot-reload. The scripting API covers entity transforms and hierarchy, component add/remove/query, entity creation/destruction, input, scene loading, and 2D physics (impulses, velocity, body type), plus a small in-game UI toolkit.

### Physics

2D physics via Box2D — rigidbodies (static/dynamic/kinematic) and box/circle colliders, exposed to both the editor and C# scripts. 3D physics is not yet implemented.

### Assets & Projects

An asset manager (editor and runtime variants) with per-type importers for textures, materials (`.tfmat`), meshes (Assimp-backed, including FBX), and scenes. Projects are `.tfproj` files; scenes serialize to YAML.

### Editor

A full editor built on Dear ImGui: scene hierarchy and inspector, content browser, viewport with gizmos and entity picking, Edit/Play/Simulate scene states with a toolbar, shadow and post-process settings panels, and a real-time profiler panel showing frame/draw-call/triangle stats.

### Profiling

Tracy-based CPU and GPU profiling (`TF_PROFILE_*` macros wrapping a first-party Tracy fork, with calibrated Vulkan GPU zones), RenderDoc in-app capture, and RAM and per-category VRAM tracking, integrated into the editor's profiler panel alongside `Renderer3D` frame statistics.

## Getting Started

Visual Studio is recommended; Timefall targets Windows only while the engine matures.

**1. Clone the repository:**

```
git clone --recursive https://github.com/AhmedYAbbas/Timefall
```

If already cloned non-recursively, run `git submodule update --init` to pull in the submodules.

**2. Install the Vulkan SDK:**

Run [`scripts/Setup-Vulkan.bat`](scripts/Setup-Vulkan.bat). It installs or verifies the pinned Vulkan SDK, which also ships Slang.

Large test assets (Sponza's textures, environment maps) are stored with Git LFS; run `git lfs install` before cloning to get them.

**3. Generate project files:**

Run [`scripts/Win-GenProjects.bat`](scripts/Win-GenProjects.bat) to generate the Visual Studio solution (`Timefall.slnx`) via premake. Re-run it any time premake scripts change or files are added/removed.

**4. Build:**

Open `Timefall.slnx` and build the `Timefall-Editor` startup project (Debug/Release/Dist configurations).
