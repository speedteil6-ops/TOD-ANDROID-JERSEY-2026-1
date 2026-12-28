# GLES mesh-buffer foundation

`GlesMeshBuffer` is the first isolated Android graphics-backend component.
It converts a parsed `assets::ModelMesh` into an interleaved GLES 3.0 vertex
buffer, optional 16-bit index buffer, and VAO. It supports the primitive types
currently represented by `ModelPrimitive`.

The class deliberately does not own shaders, materials, textures, transforms,
or animation. It is now used by the existing animated model-preview renderer for
mesh upload, dynamic CPU-skinned vertex updates, and draw submission. This is an
integration milestone, not a replacement for the Kapow renderer: the preview
shader, preview camera, and preview-only scene flow still need to be replaced
with the actual Kapow/GLES rendering architecture.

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
