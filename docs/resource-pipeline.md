# Resource pipeline foundation

This change adds shared, bounds-checked binary-reading primitives and an explicit
resource-decoder registry between MAIN payload streams and future format parsers.

## Implemented

- `BinaryReader` reads byte ranges, little-endian 8/16/32-bit integers, IEEE-754
  32-bit floats, and bounded NUL-terminated strings from `ByteSource`.
- Every read validates the requested range before touching the source.
- `ResourceDecoderRegistry` maps existing `MainAssetType` values to explicit
  decoder implementations. Duplicate registration and invalid enum values are
  rejected. A missing decoder returns `unsupported`; it is never guessed.
- `DecodedResource` represents CPU-owned data. GPU resources must be created on
  the render thread while EGL is current.
- Host tests cover endian reads, string bounds, out-of-range reads and the
  unsupported-decoder result.

## Not implemented yet

This is pipeline infrastructure, not a claim that proprietary Total Overdose
payload formats are decoded. No texture, model, animation, font, sound, movie,
fragment or cutscene decoder is registered yet. Exact layouts must be derived
from verified samples and cross-checked against independent format references.

## Related cutscene research

See [cutscene and character-stand research](cutscene-character-stand-research.md) for verified demo MAIN resource counts, the attractmode stream-info finding, format uncertainties, and the staged implementation/acceptance plan.

## Next implementation order

1. Texture / `.kpwtex`: parse one known sample and validate dimensions, format,
   mip levels, palette/swizzle and alpha before GLES upload.
2. Model: validate vertex/index layouts and material links on one known sample.
3. Animation: map skeleton and keyframes only after model structure is known.
4. Font/text and audio after their independent formats are documented.

Android import, worker scheduling and render-thread upload remain separate tasks.
Do not treat this foundation as a completed proprietary-format decoder.

## ModelAsset reader (MAIN INFO)

`ModelReader` reads a type-3 model from the MAIN INFO region using the descriptor's
`infoOffset`. It must be given `MainResources::openInfo()`; the per-resource payload is
not the source for the pointer-linked `ModelAsset` graph. The returned `ModelResource`
contains CPU-side pivots, mesh vertices, indices, texture references and optional skin
weights. It creates no graphics objects and is safe to use before an EGL/GLES context exists.

The implemented layout follows the public TOD Asset Explorer format notes and parser:

- `ModelAsset`: texture-reference list at `+0x20` (8-byte entries; name pointer at `+4`),
  pivot list pointer at `+0x30`, pivot count at `+0x34`.
- Pivot records: `0x7C` bytes; position at `+0x00`, quaternion at `+0x0C`, name pointer
  at `+0x1C`, mesh list pointer/count at `+0x24/+0x28`, parent index at `+0x58`.
- `SkinnedMeshBuffer`: `0x3C` bytes; `MeshBuffer` pointer at `+0x00`, texture-index
  vector at `+0x08/+0x0C`, LOD in low five bits of flags at `+0x38`.
- `MeshBuffer`: vertex/index buffer pointers at `+0x0C/+0x10`, skin records and per-vertex
  influence counts at `+0x44/+0x48`.
- Vertex buffer: count at `+0x00`, byte length at `+0x0C`, data pointer at `+0x10`,
  stride at `+0x14`. Supported strides are 32, 36 and 40 bytes.
- Index buffer: count at `+0x00`, primitive type at `+0x04`, 16-bit index data pointer
  at `+0x0C`. Primitive IDs 0..5 map to triangle strip/list/fan, point list, line list
  and line strip respectively (from the public TOD_tools `IndexBuffer.cpp` table).
- Skin records use a `0x60`-byte stride; four signed bone indices start at `+0x20`,
  four float weights at `+0x40`; influence counts are 16-bit values per vertex.

The reader resolves serialized self-relative pointers with checked 64-bit arithmetic,
checks all ranges/counts, validates finite vertex/pivot values, verifies parent indices and
hierarchy cycles, checks every mesh index and bone reference, rejects invalid skin weights,
and applies per-buffer plus aggregate limits for vertices, indices and geometry bytes. Geometry buffers are read in contiguous batches rather than issuing one source read per field. Two `0xBAAD....` runtime debug-fill pointers are
treated as the documented rigid-mesh placeholder case; partially initialized skin streams
are rejected rather than guessed. Skin weights are normalized after validation.

`ModelReader` is intentionally separate from `ResourceDecoder`: the latter currently receives
an individual resource payload, while model objects and their nested pointer graph reside in
MAIN INFO. Integration should therefore call `ModelReader::read(*main, asset, ...)` after the MAIN descriptor index has been validated.

### Model reader verification

The host fixture test uses the project's bundled `app/src/main/assets/shared.main` and
runs every type-3 descriptor through `ModelReader`. The current fixture contains 187 model
resources; all 187 decode successfully, producing 318 mesh records (12 skinned and 306 rigid)
and 25,150 vertices. Synthetic tests additionally cover malformed relative pointers,
invalid indices, parent cycles, invalid joint/weight data, non-finite vertex data and the
32/36/40-byte vertex layouts. Geometry arrays are read in contiguous batches to avoid a
large number of tiny random reads from the VFS.

Host verification command:

```sh
cmake -S tests -B build-tests -DTOD_ENABLE_UBSAN=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build-tests --parallel 2
ctest --test-dir build-tests --output-on-failure
```

This verifies CPU-side decoding only. It does not yet verify Android/NDK compilation,
GLES buffer upload, model transforms, animation playback or on-device rendering.

### Public format references

These are community reverse-engineering references, not official engine documentation:

- https://github.com/MikeTheSavage/tod-asset-explorer/blob/main/FORMATS.md
- https://github.com/MikeTheSavage/tod-asset-explorer/blob/main/extractor/todx/model.py
- https://github.com/Michael0ne/TOD_tools/blob/master/TOD1/IndexBuffer.cpp
- https://github.com/Michael0ne/TOD_tools/blob/master/TOD1/VertexBuffer.cpp
