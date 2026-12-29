# Direct3D Notes

[Explanation](README.md)

This describes the Direct3D HLE resource strategy captured in the original CXBX
notes. Treat it as implementation context, not as a complete modern graphics
design.

## Resource Registration Problem

Direct3D resources are awkward for CXBX because precompiled Xbox resources
(`.xpr`) can be loaded into memory manually by an Xbox title and then registered
with:

```cpp
pResource->Register(addr);
```

At that point the emulator does not naturally get a clean interception point for
the resource object's `this` pointer. The resource layout involved is:

```cpp
DWORD Common;
DWORD Data;
DWORD Lock;
```

## Resource Pointer Strategies

The first idea was to store the host `IDirect3D*` resource pointer in
`pResource->Data`. That is unsafe because some Xbox titles directly access and
modify `Data`.

Another option was to hide the host pointer inside the buffer allocated by
`Data`. That can work only while titles do not access the resource data after
registration.

The recorded method stores the host pointer in `Lock` and hijacks functions that
access the `Lock` member.

## Related graphics paths

Direct3D HLE and raw NV2A emulation are separate graphics paths. See
[LTCG D3D8](ltcg-d3d8.md) for why some titles need the latter, and the
[NV2A replay reference](../reference/nv2a-capture.md) for its offline replay boundary.

## Immediate push draws

`D3DDevice::BeginPush`/`EndPush` hand the title a block of pushbuffer words
to fill. A stream that is exactly one `BEGIN_END`, one non-incrementing
`INLINE_ARRAY` and one `END_END` describes an ordinary draw whose vertices
sit in the block, in the format of the vertex shader that is current at
`EndPush`. The raw NV2A decoder cannot draw it: the inline array carries no
vertex layout, because the real device took that layout from the state the
D3D library had already programmed. `EndPush` therefore replays such a
stream through the HLE draw path instead. A fixed-function FVF goes to
`DrawVerticesUP` with the FVF's own stride, which transforms object-space
(`XYZ`) vertices on the CPU exactly like a fixed-function `DrawVerticesUP`
call and passes pretransformed (`XYZRHW`) vertices through. A custom or
declaration-only vertex shader goes to the CPU vertex-program executor,
which reads the stride from the shader declaration. Any other stream, for
example one that programs state before drawing, still takes the replay
path while a vertex shader is bound and the raw decoder otherwise. The
`d3d_vsh_texture` conformance probe covers both FVF forms.
