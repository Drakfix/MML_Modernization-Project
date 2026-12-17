// Shaders for the game's screen-space ("transformed and lit") triangles.
// Built with fxc into headers by native\build.bat (shader model 4.0).

cbuffer Draw : register(b0)
{
    float2 app_size;      // the game's display mode, e.g. 854 x 480
    float textured;
    float flat;
    float4 fog_color;     // rgb
    float fog_start;
    float fog_end;
    float fog_on;
    float fog_from_w;     // 1 = fog depth is 1/rhw, 0 = z
    float alpha_test;
    float alpha_func;     // D3DCMPFUNC
    float alpha_ref;      // 0..1
    float z_scale;        // depth tested at z * this (gfx.h GFX_Z_BIAS_SCALE; 0 = 1)
    float specular;       // 1 = add the vertices' specular colour (the hit flash)
    float3 pad;
};

Texture2D tex : register(t0);
SamplerState smp : register(s0);

struct VSIn
{
    float4 pos : POSITION;    // x, y in pixels, z in 0..1, rhw
    float4 diffuse : COLOR0;
    float4 specular : COLOR1;
    float2 uv : TEXCOORD0;
};

struct PSIn
{
    float4 pos : SV_Position;
    float4 color : COLOR0;
    nointerpolation float4 flat_color : COLOR1;
    float2 uv : TEXCOORD0;
    float fog : FOG;
    float lin_z : TEXCOORD1;  // the game's linear z, interpolated with perspective (exact)
    float3 spec : TEXCOORD2;  // the specular colour
};

// The game's depth is linear: camera z / 16384. The rasterizer interpolates
// depth in a straight line across the screen, which is right only for values
// linear in 1 / z (like rhw). Linear z put the middle of a big triangle that
// reaches close to the camera too far away, so the ground near the camera
// lost to the cliff faces under it (issue #10: dark wedges and flicker on
// high ground). 1 - DEPTH_NEAR / z is linear in 1 / z, keeps the order,
// and stays below 1 for the far side of the big maps (z > 1 past 16384
// units). DEPTH_NEAR (4 units) is far inside the game's near plane;
// gfx_depth_of() in gfx.h is the same mapping for depth clears.
#define DEPTH_NEAR (1.0 / 4096.0)
float depth_of(float z)
{
    return z > DEPTH_NEAR ? 1.0 - DEPTH_NEAR / z : 0.0;
}

PSIn vs_main(VSIn i)
{
    PSIn o;
    float w = 1.0 / max(i.pos.w, 1e-10);
    // the game's screen edges at 0 and its mode's size: whole numbers are
    // pixel corners, as the PlayStation drew them (Direct3D 9's half-pixel
    // offset is exact only unscaled; scaled up, a full-screen fade left the
    // first row and column uncovered)
    float2 ndc = float2(i.pos.x / app_size.x * 2.0 - 1.0,
                        1.0 - i.pos.y / app_size.y * 2.0);
    // multiply through by w so texture coordinates and colours interpolate
    // with perspective, exactly like rhw did on the old pipeline
    o.pos = float4(ndc * w, depth_of(i.pos.z * (z_scale > 0.0 ? z_scale : 1.0)) * w, w);
    o.lin_z = i.pos.z;
    o.color = i.diffuse;
    o.flat_color = i.diffuse;
    o.spec = i.specular.rgb;
    o.uv = i.uv;
    float depth = fog_from_w > 0.5 ? w : i.pos.z;
    o.fog = fog_on > 0.5 ? saturate((fog_end - depth) / max(fog_end - fog_start, 1e-6)) : 1.0;
    return o;
}

bool alpha_pass(float a)
{
    int f = (int)alpha_func;
    if (f == 1) return false;                  // NEVER
    if (f == 2) return a < alpha_ref;          // LESS
    if (f == 3) return a == alpha_ref;         // EQUAL
    if (f == 4) return a <= alpha_ref;         // LESSEQUAL
    if (f == 5) return a > alpha_ref;          // GREATER
    if (f == 6) return a != alpha_ref;         // NOTEQUAL
    if (f == 7) return a >= alpha_ref;         // GREATEREQUAL
    return true;                               // ALWAYS
}

struct PSOut
{
    float4 color : SV_Target0;
    float4 depth : SV_Target1;  // effects depth in .r, written only for world geometry (blend state);
                                // .a = coverage, so alpha-blended pixels count as much as they cover
};

PSOut ps_main(PSIn i)
{
    PSOut o;
    float4 c = flat > 0.5 ? i.flat_color : i.color;
    if (textured > 0.5)
        c *= tex.Sample(smp, i.uv);
    if (specular > 0.5)
        c.rgb += i.spec;   // fixed-function order: lit colour, then + specular, then fog
    if (alpha_test > 0.5 && !alpha_pass(c.a))
        discard;
    c.rgb = lerp(fog_color.rgb, c.rgb, i.fog);
    o.color = c;
    // The game's depth is linear (camera z / 16384). Effects tools expect a
    // perspective depth buffer: store it the way ReShade's default
    // linearisation (far plane 1000) reads back as the same linear value.
    o.depth = float4(i.lin_z * 1000.0 / (1.0 + i.lin_z * 999.0), 0, 0, c.a);
    return o;
}

// ---- final blit of the rendered frame to the window ----

Texture2D scene : register(t0);
SamplerState scene_smp : register(s0);

struct BlitOut
{
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

BlitOut vs_blit(uint id : SV_VertexID)
{
    BlitOut o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.uv = uv;
    o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}

float4 ps_blit(BlitOut i) : SV_Target
{
    return scene.Sample(scene_smp, i.uv);
}

// end of frame: the effects depth (every visible surface, including the ones
// the game draws without writing depth) replaces the depth buffer
Texture2D<float> effects_depth : register(t0);

float ps_depth_copy(BlitOut i) : SV_Depth
{
    return effects_depth.Load(int3(i.pos.xy, 0));
}

// [debug] show_depth=1: the effects depth instead of the picture (linear, x4)
float4 ps_show_depth(BlitOut i) : SV_Target
{
    uint w, h;
    effects_depth.GetDimensions(w, h);
    float d = effects_depth.Load(int3(i.uv * float2(w, h), 0));
    d = d / (1000.0 - d * 999.0);
    return float4(saturate(d * 4.0).xxx, 1.0);
}

// ---- our own UI (in-game menu) over the final picture, in window pixels ----

cbuffer UI : register(b0)
{
    float2 ui_inv_size;   // 1 / window size
    float2 ui_pad;
};

Texture2D ui_font : register(t0);
SamplerState ui_smp : register(s0);

struct UIIn
{
    float2 pos : POSITION;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
};

struct UIOut
{
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
};

UIOut vs_ui(UIIn i)
{
    UIOut o;
    o.pos = float4(i.pos.x * ui_inv_size.x * 2.0 - 1.0, 1.0 - i.pos.y * ui_inv_size.y * 2.0, 0.0, 1.0);
    o.uv = i.uv;
    o.color = i.color;
    return o;
}

// the font atlas holds coverage in red; texel (0,0) is solid for plain rectangles
float4 ps_ui(UIOut i) : SV_Target
{
    return float4(i.color.rgb, i.color.a * ui_font.Sample(ui_smp, i.uv).r);
}
