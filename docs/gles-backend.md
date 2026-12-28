# GLES mesh-buffer foundation

`GlesMeshBuffer` is the first isolated Android graphics-backend component.
It converts a parsed `assets::ModelMesh` into an interleaved GLES 3.0 vertex
buffer, optional 16-bit index buffer, and VAO. It supports the primitive types
currently represented by `ModelPrimitive`.

The class deliberately does not own shaders, materials, textures, transforms,
or animation. Those are separate integration tasks; this component is not a
replacement for the Kapow renderer and is not yet wired into the preview engine.

GPU lifetime is explicit:
- call `release()` on the RenderThread while its EGL context is current;
- call `abandon()` after context loss, without issuing GL calls;
- the destructor performs no GL calls.

Vertex attribute contract:
- location 0: position, three floats;
- location 1: normal, three floats;
- location 2: UV0, two floats.

Skinning remains CPU-side in the existing model-preview path. A later renderer
integration must either stream deformed vertices or implement GPU skinning.
