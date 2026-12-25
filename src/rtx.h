// Ray tracing side of the graphics option: the game's triangles caught as they are drawn (rtx.cpp).
#pragma once
#include <d3d12.h>
struct Shape {                  // one caught draw, as the shaders read it (rtx.hlsl)
    u32 first;                  // its first vertex; three per triangle
    u32 flags;                  // 1 holes where the texture's alpha is low, 2 a glow (added to the picture), 4 a body, 8 blended: solid where its alpha is high,
                                // 32 a shine: the painted reflection under a carved layer (bronze doors, shields)
    float alpha_ref;
    u32 tex;                    // its texture's place in the descriptor heap
    float uv_x, uv_y;           // texture coordinates times this
    u32 pad[2];
};
struct Eye { float pos[3], right[3], up[3], fwd[3], tan_x, tan_y; };
#define SHAPE_STRIDE 36         // a caught vertex: x, y, w of the clip position, uv, colour
#define MAX_SHAPES 2048         // caught per frame
#define KEPT_SHAPES 6144        // remembered; their textures come first in the descriptor heap
#define KEPT_AT 0u
void rtx_setup();                                       // once, at the first lit frame
bool rtx_ready();                                       // the card can trace and the catching hooks are in
// the frame's acceleration structure from what was caught; dyn_at: where in the heap this frame's textures go
int rtx_build(ID3D12GraphicsCommandList* cl, const Eye& eye, u32 dyn_at, u64 frame);
void rtx_done(ID3D12GraphicsCommandList* cl);           // after the last ray of the frame
void rtx_forget();                                      // a level was left: nothing remembered is true any more
extern D3D12_CPU_DESCRIPTOR_HANDLE g_rtx_heap;          // graphics.cpp's descriptor heap
extern UINT g_rtx_inc;
extern ID3D12DescriptorHeap* g_rtx_srv;
void rtx_normals(const void* code, size_t n);            // the compute shader that finds the corners' directions (normals.hlsl)
extern D3D12_GPU_VIRTUAL_ADDRESS g_rtx_norms, g_rtx_tlas, g_rtx_shapes, g_rtx_verts, g_rtx_cells;
extern ID3D12Resource* g_rtx_motion;                    // the port's motion vectors this frame (NULL: none), as a render target
extern u32 g_rtx_tris, g_rtx_solid, g_rtx_glow, g_rtx_lost, g_rtx_kept, g_rtx_places, g_rtx_unseen;
extern bool g_rtx_no_veil;                              // the game's own fog and dust sheets are left out
extern "C" bool g_rtx_want;                             // off: nothing is caught
