// Shared platform-neutral post-processing kernels. Metal and Vulkan compile this
// file at build time and consume the same entry points through Slang.

struct LutParams
{
    uint width;
    uint height;
    uint channels;
    uint table_size;
    uint per_channel;
};

struct ShadingParams
{
    uint width;
    uint height;
    uint channels;
    float strength;
};

struct CropParams
{
    uint full_width;
    uint full_height;
    uint crop_x;
    uint crop_y;
    uint dst_width;
    uint dst_height;
    uint channels;
};

struct ResizeParams
{
    uint full_width;
    uint full_height;
    uint source_width;
    uint source_height;
    uint crop_x;
    uint crop_y;
    uint output_width;
    uint output_height;
    uint channels;
    uint scale_mode;
    uint content_width;
    uint content_height;
    uint offset_x;
    uint offset_y;
    float visible_width;
    float visible_height;
    float origin_x;
    float origin_y;
};

struct ColorMatrixParams
{
    uint width;
    uint height;
    float c00;
    float c01;
    float c02;
    float c10;
    float c11;
    float c12;
    float c20;
    float c21;
    float c22;
};

struct ColorAdjustmentParams
{
    uint width;
    uint height;
    uint channels;
    float brightness;
    float contrast;
    float saturation;
    float balance_r;
    float balance_g;
    float balance_b;
};

struct BackgroundTileParams
{
    uint width;
    uint height;
    uint channels;
    uint tile_size;
    uint tile_columns;
    uint tile_rows;
};

struct BackgroundReferenceParams
{
    uint tile_count;
};

struct BackgroundSmoothParams
{
    uint tile_columns;
    uint tile_rows;
    float luma_ratio;
    float chroma_limit;
    float sample_weight_floor;
    float fill_confidence;
};

struct BackgroundRefineParams
{
    uint tile_columns;
    uint tile_rows;
    float strength;
    float color_sigma;
};

struct BackgroundSeedParams
{
    uint width;
    uint height;
    uint channels;
    uint tile_columns;
    uint tile_rows;
    float target;
    float seed_threshold;
};

struct BackgroundApplyParams
{
    uint width;
    uint height;
    uint channels;
    uint tile_columns;
    uint tile_rows;
    float strength;
    float target;
    float near_density_low;
    float near_density_high;
    float far_density_low;
    float far_density_high;
};

struct SampleParams
{
    uint width;
    uint height;
    uint channels;
    uint step;
};

struct StencilParams
{
    uint width;
    uint height;
    uint channels;
    float strength;
};

struct UnsharpHorizontalParams
{
    uint width;
    uint height;
    uint channels;
    uint half_extent;
    uint kernel_size;
};

struct UnsharpVerticalParams
{
    uint width;
    uint height;
    uint channels;
    uint half_extent;
    uint kernel_size;
    float amount;
};

struct GrayscaleParams
{
    uint width;
    uint height;
};

struct BinaryParams
{
    uint width;
    uint height;
    uint channels;
    uint bytes_per_row;
};

[ForceInline]
float unit_from_u8(uint value)
{
    return float(value) * (1.0 / 255.0);
}

[ForceInline]
float unit_from_u16(uint value)
{
    return float(value) * (1.0 / 65535.0);
}

[ForceInline]
uint8_t quantize_u8(float value)
{
    if (!(value > 0.0))
    {
        return uint8_t(0);
    }
    if (value >= 1.0)
    {
        return uint8_t(255);
    }
    return uint8_t(floor(value * 255.0 + 0.5));
}

[ForceInline]
uint16_t quantize_u16(float value)
{
    if (!(value > 0.0))
    {
        return uint16_t(0);
    }
    if (value >= 1.0)
    {
        return uint16_t(65535);
    }
    return uint16_t(floor(value * 65535.0 + 0.5));
}

[ForceInline]
uint quantize_u16_raw(float value)
{
    if (!(value > 0.0))
    {
        return 0u;
    }
    if (value >= 65535.0)
    {
        return 65535u;
    }
    return uint(floor(value + 0.5));
}

[ForceInline]
float luma_of(float r, float g, float b)
{
    return 0.2126 * r + 0.7152 * g + 0.0722 * b;
}

[ForceInline]
uint ordered_threshold_index(uint x, uint y)
{
    uint index = (y & 3u) * 4u + (x & 3u);
    if (index == 0u) return 0u;
    if (index == 1u) return 8u;
    if (index == 2u) return 2u;
    if (index == 3u) return 10u;
    if (index == 4u) return 12u;
    if (index == 5u) return 4u;
    if (index == 6u) return 14u;
    if (index == 7u) return 6u;
    if (index == 8u) return 3u;
    if (index == 9u) return 11u;
    if (index == 10u) return 1u;
    if (index == 11u) return 9u;
    if (index == 12u) return 15u;
    if (index == 13u) return 7u;
    if (index == 14u) return 13u;
    return 5u;
}

[ForceInline]
float ordered_threshold(uint x, uint y)
{
    return (float(ordered_threshold_index(x, y)) + 0.5) / 16.0;
}

[ForceInline]
float background_luma(float r, float g, float b)
{
    return 0.2126 * r + 0.7152 * g + 0.0722 * b;
}

[ForceInline]
float background_kernel_weight(int offset)
{
    int a = offset < 0 ? -offset : offset;
    if (a == 0) return 20.0;
    if (a == 1) return 15.0;
    if (a == 2) return 6.0;
    return 1.0;
}

[ForceInline]
float background_smoothstep(float edge0, float edge1, float value)
{
    if (!(edge1 > edge0))
    {
        return value >= edge1 ? 1.0 : 0.0;
    }
    float t = clamp((value - edge0) / (edge1 - edge0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

[ForceInline]
float clamped_tile_coordinate(float coordinate, uint tile_count)
{
    if (tile_count == 0u || !(coordinate > 0.0))
    {
        return 0.0;
    }
    float maximum = float(tile_count - 1u);
    return coordinate < maximum ? coordinate : maximum;
}

[ForceInline]
uint clamped_tile_index(float coordinate, uint tile_count)
{
    if (tile_count == 0u || !(coordinate > 0.0))
    {
        return 0u;
    }
    float maximum = float(tile_count - 1u);
    if (!(coordinate < maximum))
    {
        return tile_count - 1u;
    }
    return min(uint(floor(coordinate)), tile_count - 1u);
}

[ForceInline]
void compare_swap_u32(inout uint lhs, inout uint rhs)
{
    uint low = min(lhs, rhs);
    uint high = max(lhs, rhs);
    lhs = low;
    rhs = high;
}

[ForceInline]
uint median_of_nine_u32(uint v0,
                        uint v1,
                        uint v2,
                        uint v3,
                        uint v4,
                        uint v5,
                        uint v6,
                        uint v7,
                        uint v8)
{
    compare_swap_u32(v1, v2);
    compare_swap_u32(v4, v5);
    compare_swap_u32(v7, v8);
    compare_swap_u32(v0, v1);
    compare_swap_u32(v3, v4);
    compare_swap_u32(v6, v7);
    compare_swap_u32(v1, v2);
    compare_swap_u32(v4, v5);
    compare_swap_u32(v7, v8);
    compare_swap_u32(v0, v3);
    compare_swap_u32(v5, v8);
    compare_swap_u32(v4, v7);
    compare_swap_u32(v3, v6);
    compare_swap_u32(v1, v4);
    compare_swap_u32(v2, v5);
    compare_swap_u32(v4, v7);
    compare_swap_u32(v4, v2);
    compare_swap_u32(v6, v4);
    compare_swap_u32(v4, v2);
    return v4;
}

[ForceInline]
uint median_of_window_u32(inout uint values[9], uint count)
{
    for (uint i = 1; i < count; ++i)
    {
        uint key = values[i];
        int j = int(i) - 1;
        while (j >= 0 && values[j] > key)
        {
            values[j + 1] = values[j];
            --j;
        }
        values[j + 1] = key;
    }
    return values[count / 2u];
}

[ForceInline]
uint dispatch_index(uint3 tid)
{
    // Metal submits a one-dimensional grid (tid.y == tid.z == 0). Vulkan tiles the
    // linear invocation space across x/y/z when a large image would exceed the
    // device's per-axis workgroup count limit. The layer size is 256 workgroups of
    // 64x1x1, or 16384 * 256 = 4194304 invocations.
    return tid.x + tid.y * 16384u + tid.z * 4194304u;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void apply_lut_8(
    ConstantBuffer<LutParams> params,
    StructuredBuffer<uint8_t> src,
    RWStructuredBuffer<uint8_t> dst,
    StructuredBuffer<uint8_t> lut,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        uint table_index = (params.per_channel != 0u ? c : 0u) * params.table_size + uint(src[base + c]);
        dst[base + c] = lut[table_index];
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void apply_lut_16(
    ConstantBuffer<LutParams> params,
    StructuredBuffer<uint16_t> src,
    RWStructuredBuffer<uint16_t> dst,
    StructuredBuffer<uint16_t> lut,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        uint table_index = (params.per_channel != 0u ? c : 0u) * params.table_size + uint(src[base + c]);
        dst[base + c] = lut[table_index];
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void background_tiles_8(
    ConstantBuffer<BackgroundTileParams> params,
    StructuredBuffer<uint8_t> src,
    RWStructuredBuffer<float> tile_map,
    uint3 tid : SV_DispatchThreadID)
{
    uint tile = dispatch_index(tid);
    uint tile_count = params.tile_columns * params.tile_rows;
    if (tile >= tile_count) return;
    uint tx = tile % params.tile_columns;
    uint ty = tile / params.tile_columns;
    uint x0 = tx * params.tile_size;
    uint y0 = ty * params.tile_size;
    uint x1 = min(x0 + params.tile_size, params.width);
    uint y1 = min(y0 + params.tile_size, params.height);
    float max_luma = 0.0;
    for (uint y = y0; y < y1; ++y)
    {
        for (uint x = x0; x < x1; ++x)
        {
            uint base = (y * params.width + x) * params.channels;
            float r = float(src[base]) * (1.0 / 255.0);
            float g = params.channels > 1u ? float(src[base + 1u]) * (1.0 / 255.0) : r;
            float b = params.channels > 2u ? float(src[base + 2u]) * (1.0 / 255.0) : r;
            max_luma = max(max_luma, background_luma(r, g, b));
        }
    }
    uint out_base = tile * 4u;
    if (!(max_luma > 0.0))
    {
        tile_map[out_base + 0u] = 0.0;
        tile_map[out_base + 1u] = 0.0;
        tile_map[out_base + 2u] = 0.0;
        tile_map[out_base + 3u] = 0.0;
        return;
    }
    float threshold = 0.75 * max_luma;
    float sum_r = 0.0;
    float sum_g = 0.0;
    float sum_b = 0.0;
    uint selected = 0u;
    for (uint y = y0; y < y1; ++y)
    {
        for (uint x = x0; x < x1; ++x)
        {
            uint base = (y * params.width + x) * params.channels;
            float r = float(src[base]) * (1.0 / 255.0);
            float g = params.channels > 1u ? float(src[base + 1u]) * (1.0 / 255.0) : r;
            float b = params.channels > 2u ? float(src[base + 2u]) * (1.0 / 255.0) : r;
            if (background_luma(r, g, b) >= threshold)
            {
                sum_r += r;
                sum_g += g;
                sum_b += b;
                ++selected;
            }
        }
    }
    if (selected == 0u)
    {
        tile_map[out_base + 0u] = 0.0;
        tile_map[out_base + 1u] = 0.0;
        tile_map[out_base + 2u] = 0.0;
        tile_map[out_base + 3u] = 0.0;
        return;
    }
    float inverse = 1.0 / float(selected);
    float selected_fraction = float(selected) / float((x1 - x0) * (y1 - y0));
    tile_map[out_base + 0u] = sum_r * inverse;
    tile_map[out_base + 1u] = params.channels > 1u ? sum_g * inverse : sum_r * inverse;
    tile_map[out_base + 2u] = params.channels > 2u ? sum_b * inverse : sum_r * inverse;
    tile_map[out_base + 3u] = min(1.0, selected_fraction / 0.20);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void background_tiles_16(
    ConstantBuffer<BackgroundTileParams> params,
    StructuredBuffer<uint16_t> src,
    RWStructuredBuffer<float> tile_map,
    uint3 tid : SV_DispatchThreadID)
{
    uint tile = dispatch_index(tid);
    uint tile_count = params.tile_columns * params.tile_rows;
    if (tile >= tile_count) return;
    uint tx = tile % params.tile_columns;
    uint ty = tile / params.tile_columns;
    uint x0 = tx * params.tile_size;
    uint y0 = ty * params.tile_size;
    uint x1 = min(x0 + params.tile_size, params.width);
    uint y1 = min(y0 + params.tile_size, params.height);
    float max_luma = 0.0;
    for (uint y = y0; y < y1; ++y)
    {
        for (uint x = x0; x < x1; ++x)
        {
            uint base = (y * params.width + x) * params.channels;
            float r = float(src[base]) * (1.0 / 65535.0);
            float g = params.channels > 1u ? float(src[base + 1u]) * (1.0 / 65535.0) : r;
            float b = params.channels > 2u ? float(src[base + 2u]) * (1.0 / 65535.0) : r;
            max_luma = max(max_luma, background_luma(r, g, b));
        }
    }
    uint out_base = tile * 4u;
    if (!(max_luma > 0.0))
    {
        tile_map[out_base + 0u] = 0.0;
        tile_map[out_base + 1u] = 0.0;
        tile_map[out_base + 2u] = 0.0;
        tile_map[out_base + 3u] = 0.0;
        return;
    }
    float threshold = 0.75 * max_luma;
    float sum_r = 0.0;
    float sum_g = 0.0;
    float sum_b = 0.0;
    uint selected = 0u;
    for (uint y = y0; y < y1; ++y)
    {
        for (uint x = x0; x < x1; ++x)
        {
            uint base = (y * params.width + x) * params.channels;
            float r = float(src[base]) * (1.0 / 65535.0);
            float g = params.channels > 1u ? float(src[base + 1u]) * (1.0 / 65535.0) : r;
            float b = params.channels > 2u ? float(src[base + 2u]) * (1.0 / 65535.0) : r;
            if (background_luma(r, g, b) >= threshold)
            {
                sum_r += r;
                sum_g += g;
                sum_b += b;
                ++selected;
            }
        }
    }
    if (selected == 0u)
    {
        tile_map[out_base + 0u] = 0.0;
        tile_map[out_base + 1u] = 0.0;
        tile_map[out_base + 2u] = 0.0;
        tile_map[out_base + 3u] = 0.0;
        return;
    }
    float inverse = 1.0 / float(selected);
    float selected_fraction = float(selected) / float((x1 - x0) * (y1 - y0));
    tile_map[out_base + 0u] = sum_r * inverse;
    tile_map[out_base + 1u] = params.channels > 1u ? sum_g * inverse : sum_r * inverse;
    tile_map[out_base + 2u] = params.channels > 2u ? sum_b * inverse : sum_r * inverse;
    tile_map[out_base + 3u] = min(1.0, selected_fraction / 0.20);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void background_reference(
    ConstantBuffer<BackgroundReferenceParams> params,
    StructuredBuffer<float> tile_map,
    RWStructuredBuffer<float> reference,
    uint3 tid : SV_DispatchThreadID)
{
    if (dispatch_index(tid) != 0u) return;
    float total_weight = 0.0;
    float weighted_luma = 0.0;
    for (uint i = 0u; i < params.tile_count; ++i)
    {
        uint base = i * 4u;
        float w = tile_map[base + 3u];
        if (w > 0.0)
        {
            float l = background_luma(tile_map[base + 0u], tile_map[base + 1u], tile_map[base + 2u]);
            total_weight += w;
            weighted_luma += l * w;
        }
    }
    if (!(total_weight > 0.0))
    {
        reference[0] = 0.0;
        return;
    }
    float mean_luma = weighted_luma / total_weight;
    float selected_weight = 0.0;
    float selected_luma = 0.0;
    for (uint i = 0u; i < params.tile_count; ++i)
    {
        uint base = i * 4u;
        float w = tile_map[base + 3u];
        if (w > 0.0)
        {
            float l = background_luma(tile_map[base + 0u], tile_map[base + 1u], tile_map[base + 2u]);
            if (l >= mean_luma)
            {
                selected_weight += w;
                selected_luma += l * w;
            }
        }
    }
    reference[0] = selected_weight > 0.0 ? selected_luma / selected_weight : mean_luma;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void background_smooth(
    ConstantBuffer<BackgroundSmoothParams> params,
    StructuredBuffer<float> tile_map,
    StructuredBuffer<float> reference,
    RWStructuredBuffer<float> background,
    uint3 tid : SV_DispatchThreadID)
{
    uint tile_count = params.tile_columns * params.tile_rows;
    uint tile = dispatch_index(tid);
    if (tile >= tile_count) return;
    uint tx = tile % params.tile_columns;
    uint ty = tile / params.tile_columns;
    float reference_luma = reference[0];
    uint out_base = tile * 4u;
    if (!(reference_luma > 0.20))
    {
        background[out_base + 0u] = 1.0;
        background[out_base + 1u] = 1.0;
        background[out_base + 2u] = 1.0;
        background[out_base + 3u] = 0.0;
        return;
    }
    uint self_base = tile * 4u;
    float self_weight = tile_map[self_base + 3u];
    float self_r = tile_map[self_base + 0u];
    float self_g = tile_map[self_base + 1u];
    float self_b = tile_map[self_base + 2u];
    float self_luma = background_luma(self_r, self_g, self_b);
    float self_chroma = max(self_r, max(self_g, self_b)) - min(self_r, min(self_g, self_b));
    if (self_weight > params.sample_weight_floor && self_luma >= params.luma_ratio * reference_luma &&
        self_chroma <= params.chroma_limit)
    {
        background[out_base + 0u] = self_r;
        background[out_base + 1u] = self_g;
        background[out_base + 2u] = self_b;
        background[out_base + 3u] = self_weight;
        return;
    }
    float sum_r = 0.0;
    float sum_g = 0.0;
    float sum_b = 0.0;
    float sum_weight = 0.0;
    for (int dy = -3; dy <= 3; ++dy)
    {
        int y = int(ty) + dy;
        if (y < 0 || y >= int(params.tile_rows)) continue;
        for (int dx = -3; dx <= 3; ++dx)
        {
            int x = int(tx) + dx;
            if (x < 0 || x >= int(params.tile_columns)) continue;
            uint base = (uint(y) * params.tile_columns + uint(x)) * 4u;
            float w = tile_map[base + 3u];
            if (!(w > params.sample_weight_floor)) continue;
            float r = tile_map[base + 0u];
            float g = tile_map[base + 1u];
            float b = tile_map[base + 2u];
            float l = background_luma(r, g, b);
            float chroma_value = max(r, max(g, b)) - min(r, min(g, b));
            if (l < params.luma_ratio * reference_luma || chroma_value > params.chroma_limit) continue;
            float spatial = background_kernel_weight(dx) * background_kernel_weight(dy);
            float weight = w * spatial;
            sum_r += r * weight;
            sum_g += g * weight;
            sum_b += b * weight;
            sum_weight += weight;
        }
    }
    if (sum_weight > 1.0e-8)
    {
        float inverse = 1.0 / sum_weight;
        background[out_base + 0u] = sum_r * inverse;
        background[out_base + 1u] = sum_g * inverse;
        background[out_base + 2u] = sum_b * inverse;
        background[out_base + 3u] = params.fill_confidence;
    }
    else
    {
        background[out_base + 0u] = 1.0;
        background[out_base + 1u] = 1.0;
        background[out_base + 2u] = 1.0;
        background[out_base + 3u] = 0.0;
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void background_refine(
    ConstantBuffer<BackgroundRefineParams> params,
    StructuredBuffer<float> source,
    RWStructuredBuffer<float> refined,
    uint3 tid : SV_DispatchThreadID)
{
    uint tile_count = params.tile_columns * params.tile_rows;
    uint tile = dispatch_index(tid);
    if (tile >= tile_count) return;
    uint tx = tile % params.tile_columns;
    uint ty = tile / params.tile_columns;
    uint center_base = tile * 4u;
    float center_r = source[center_base + 0u];
    float center_g = source[center_base + 1u];
    float center_b = source[center_base + 2u];
    float center_weight = source[center_base + 3u];
    float sum_r = 0.0;
    float sum_g = 0.0;
    float sum_b = 0.0;
    float sum_weight = 0.0;
    for (int dy = -2; dy <= 2; ++dy)
    {
        int y = int(ty) + dy;
        if (y < 0 || y >= int(params.tile_rows)) continue;
        for (int dx = -2; dx <= 2; ++dx)
        {
            int x = int(tx) + dx;
            if (x < 0 || x >= int(params.tile_columns)) continue;
            uint base = (uint(y) * params.tile_columns + uint(x)) * 4u;
            float weight = source[base + 3u];
            if (!(weight > 0.0)) continue;
            float r = source[base + 0u];
            float g = source[base + 1u];
            float b = source[base + 2u];
            float color_weight = 1.0;
            if (center_weight > 0.0)
            {
                float difference = max(abs(r - center_r), max(abs(g - center_g), abs(b - center_b)));
                float scaled = difference / params.color_sigma;
                color_weight = 1.0 / (1.0 + scaled * scaled);
            }
            float spatial = background_kernel_weight(dx) * background_kernel_weight(dy);
            float final_weight = weight * spatial * color_weight;
            sum_r += r * final_weight;
            sum_g += g * final_weight;
            sum_b += b * final_weight;
            sum_weight += final_weight;
        }
    }
    if (sum_weight > 1.0e-8)
    {
        float inverse = 1.0 / sum_weight;
        float average_r = sum_r * inverse;
        float average_g = sum_g * inverse;
        float average_b = sum_b * inverse;
        if (center_weight > 0.0)
        {
            refined[center_base + 0u] = center_r + params.strength * (average_r - center_r);
            refined[center_base + 1u] = center_g + params.strength * (average_g - center_g);
            refined[center_base + 2u] = center_b + params.strength * (average_b - center_b);
        }
        else
        {
            refined[center_base + 0u] = average_r;
            refined[center_base + 1u] = average_g;
            refined[center_base + 2u] = average_b;
        }
        refined[center_base + 3u] = center_weight;
    }
    else
    {
        refined[center_base + 0u] = center_r;
        refined[center_base + 1u] = center_g;
        refined[center_base + 2u] = center_b;
        refined[center_base + 3u] = center_weight;
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void background_seed_8(
    ConstantBuffer<BackgroundSeedParams> params,
    StructuredBuffer<uint8_t> src,
    StructuredBuffer<float> background,
    RWStructuredBuffer<uint8_t> seeds,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    float grid_x = (float(x) + 0.5) * float(params.tile_columns) / float(params.width) - 0.5;
    float grid_y = (float(y) + 0.5) * float(params.tile_rows) / float(params.height) - 0.5;
    float clamped_x = clamped_tile_coordinate(grid_x, params.tile_columns);
    float clamped_y = clamped_tile_coordinate(grid_y, params.tile_rows);
    uint x0 = clamped_tile_index(grid_x, params.tile_columns);
    uint y0 = clamped_tile_index(grid_y, params.tile_rows);
    uint x1 = min(x0 + 1u, params.tile_columns - 1u);
    uint y1 = min(y0 + 1u, params.tile_rows - 1u);
    float fx = clamped_x - float(x0);
    float fy = clamped_y - float(y0);
    uint base = pixel * params.channels;
    float minimum = 1.0;
    for (uint c = 0u; c < params.channels; ++c)
    {
        uint i00 = (y0 * params.tile_columns + x0) * 4u + c;
        uint i10 = (y0 * params.tile_columns + x1) * 4u + c;
        uint i01 = (y1 * params.tile_columns + x0) * 4u + c;
        uint i11 = (y1 * params.tile_columns + x1) * 4u + c;
        float top = background[i00] * (1.0 - fx) + background[i10] * fx;
        float bottom = background[i01] * (1.0 - fx) + background[i11] * fx;
        float bg = max(top * (1.0 - fy) + bottom * fy, 0.05);
        float gain = clamp(params.target / bg, 1.0, 4.0);
        float value = clamp(float(src[base + c]) * (1.0 / 255.0) * gain, 0.0, 1.0);
        minimum = min(minimum, value);
    }
    seeds[pixel] = 1.0 - minimum > params.seed_threshold ? uint8_t(1) : uint8_t(0);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void background_seed_16(
    ConstantBuffer<BackgroundSeedParams> params,
    StructuredBuffer<uint16_t> src,
    StructuredBuffer<float> background,
    RWStructuredBuffer<uint8_t> seeds,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    float grid_x = (float(x) + 0.5) * float(params.tile_columns) / float(params.width) - 0.5;
    float grid_y = (float(y) + 0.5) * float(params.tile_rows) / float(params.height) - 0.5;
    float clamped_x = clamped_tile_coordinate(grid_x, params.tile_columns);
    float clamped_y = clamped_tile_coordinate(grid_y, params.tile_rows);
    uint x0 = clamped_tile_index(grid_x, params.tile_columns);
    uint y0 = clamped_tile_index(grid_y, params.tile_rows);
    uint x1 = min(x0 + 1u, params.tile_columns - 1u);
    uint y1 = min(y0 + 1u, params.tile_rows - 1u);
    float fx = clamped_x - float(x0);
    float fy = clamped_y - float(y0);
    uint base = pixel * params.channels;
    float minimum = 1.0;
    for (uint c = 0u; c < params.channels; ++c)
    {
        uint i00 = (y0 * params.tile_columns + x0) * 4u + c;
        uint i10 = (y0 * params.tile_columns + x1) * 4u + c;
        uint i01 = (y1 * params.tile_columns + x0) * 4u + c;
        uint i11 = (y1 * params.tile_columns + x1) * 4u + c;
        float top = background[i00] * (1.0 - fx) + background[i10] * fx;
        float bottom = background[i01] * (1.0 - fx) + background[i11] * fx;
        float bg = max(top * (1.0 - fy) + bottom * fy, 0.05);
        float gain = clamp(params.target / bg, 1.0, 4.0);
        float value = clamp(float(src[base + c]) * (1.0 / 65535.0) * gain, 0.0, 1.0);
        minimum = min(minimum, value);
    }
    seeds[pixel] = 1.0 - minimum > params.seed_threshold ? uint8_t(1) : uint8_t(0);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void background_apply_8(
    ConstantBuffer<BackgroundApplyParams> params,
    StructuredBuffer<uint8_t> src,
    RWStructuredBuffer<uint8_t> dst,
    StructuredBuffer<float> background,
    StructuredBuffer<uint8_t> seeds,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    float grid_x = (float(x) + 0.5) * float(params.tile_columns) / float(params.width) - 0.5;
    float grid_y = (float(y) + 0.5) * float(params.tile_rows) / float(params.height) - 0.5;
    float clamped_x = clamped_tile_coordinate(grid_x, params.tile_columns);
    float clamped_y = clamped_tile_coordinate(grid_y, params.tile_rows);
    uint x0 = clamped_tile_index(grid_x, params.tile_columns);
    uint y0 = clamped_tile_index(grid_y, params.tile_rows);
    uint x1 = min(x0 + 1u, params.tile_columns - 1u);
    uint y1 = min(y0 + 1u, params.tile_rows - 1u);
    float fx = clamped_x - float(x0);
    float fy = clamped_y - float(y0);
    uint base = pixel * params.channels;
    float values[3];
    for (uint c = 0u; c < params.channels; ++c)
    {
        uint i00 = (y0 * params.tile_columns + x0) * 4u + c;
        uint i10 = (y0 * params.tile_columns + x1) * 4u + c;
        uint i01 = (y1 * params.tile_columns + x0) * 4u + c;
        uint i11 = (y1 * params.tile_columns + x1) * 4u + c;
        float top = background[i00] * (1.0 - fx) + background[i10] * fx;
        float bottom = background[i01] * (1.0 - fx) + background[i11] * fx;
        float bg = max(top * (1.0 - fy) + bottom * fy, 0.05);
        float gain = clamp(params.target / bg, 1.0, 4.0);
        values[c] = clamp(float(src[base + c]) * (1.0 / 255.0) * gain, 0.0, 1.0);
    }
    float minimum = 1.0;
    for (uint c = 0u; c < params.channels; ++c)
    {
        minimum = min(minimum, values[c]);
    }
    uint supported = 0u;
    for (int dy = -2; dy <= 2 && supported == 0u; ++dy)
    {
        int sy = int(y) + dy;
        sy = sy < 0 ? 0 : (sy >= int(params.height) ? int(params.height) - 1 : sy);
        for (int dx = -2; dx <= 2; ++dx)
        {
            int sx = int(x) + dx;
            sx = sx < 0 ? 0 : (sx >= int(params.width) ? int(params.width) - 1 : sx);
            if (seeds[uint(sy) * params.width + uint(sx)] != 0u)
            {
                supported = 1u;
                break;
            }
        }
    }
    float density = 1.0 - minimum;
    float alpha = supported != 0u
        ? background_smoothstep(params.near_density_low, params.near_density_high, density)
        : background_smoothstep(params.far_density_low, params.far_density_high, density);
    for (uint c = 0u; c < params.channels; ++c)
    {
        float original = float(src[base + c]) * (1.0 / 255.0);
        float matte = 1.0 - alpha * (1.0 - values[c]);
        float blended = original + params.strength * (matte - original);
        dst[base + c] = quantize_u8(blended);
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void background_apply_16(
    ConstantBuffer<BackgroundApplyParams> params,
    StructuredBuffer<uint16_t> src,
    RWStructuredBuffer<uint16_t> dst,
    StructuredBuffer<float> background,
    StructuredBuffer<uint8_t> seeds,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    float grid_x = (float(x) + 0.5) * float(params.tile_columns) / float(params.width) - 0.5;
    float grid_y = (float(y) + 0.5) * float(params.tile_rows) / float(params.height) - 0.5;
    float clamped_x = clamped_tile_coordinate(grid_x, params.tile_columns);
    float clamped_y = clamped_tile_coordinate(grid_y, params.tile_rows);
    uint x0 = clamped_tile_index(grid_x, params.tile_columns);
    uint y0 = clamped_tile_index(grid_y, params.tile_rows);
    uint x1 = min(x0 + 1u, params.tile_columns - 1u);
    uint y1 = min(y0 + 1u, params.tile_rows - 1u);
    float fx = clamped_x - float(x0);
    float fy = clamped_y - float(y0);
    uint base = pixel * params.channels;
    float values[3];
    for (uint c = 0u; c < params.channels; ++c)
    {
        uint i00 = (y0 * params.tile_columns + x0) * 4u + c;
        uint i10 = (y0 * params.tile_columns + x1) * 4u + c;
        uint i01 = (y1 * params.tile_columns + x0) * 4u + c;
        uint i11 = (y1 * params.tile_columns + x1) * 4u + c;
        float top = background[i00] * (1.0 - fx) + background[i10] * fx;
        float bottom = background[i01] * (1.0 - fx) + background[i11] * fx;
        float bg = max(top * (1.0 - fy) + bottom * fy, 0.05);
        float gain = clamp(params.target / bg, 1.0, 4.0);
        values[c] = clamp(float(src[base + c]) * (1.0 / 65535.0) * gain, 0.0, 1.0);
    }
    float minimum = 1.0;
    for (uint c = 0u; c < params.channels; ++c)
    {
        minimum = min(minimum, values[c]);
    }
    uint supported = 0u;
    for (int dy = -2; dy <= 2 && supported == 0u; ++dy)
    {
        int sy = int(y) + dy;
        sy = sy < 0 ? 0 : (sy >= int(params.height) ? int(params.height) - 1 : sy);
        for (int dx = -2; dx <= 2; ++dx)
        {
            int sx = int(x) + dx;
            sx = sx < 0 ? 0 : (sx >= int(params.width) ? int(params.width) - 1 : sx);
            if (seeds[uint(sy) * params.width + uint(sx)] != 0u)
            {
                supported = 1u;
                break;
            }
        }
    }
    float density = 1.0 - minimum;
    float alpha = supported != 0u
        ? background_smoothstep(params.near_density_low, params.near_density_high, density)
        : background_smoothstep(params.far_density_low, params.far_density_high, density);
    for (uint c = 0u; c < params.channels; ++c)
    {
        float original = float(src[base + c]) * (1.0 / 65535.0);
        float matte = 1.0 - alpha * (1.0 - values[c]);
        float blended = original + params.strength * (matte - original);
        dst[base + c] = quantize_u16(blended);
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void apply_shading_8(
    ConstantBuffer<ShadingParams> params,
    StructuredBuffer<uint8_t> src,
    RWStructuredBuffer<uint8_t> dst,
    StructuredBuffer<float> dark,
    StructuredBuffer<float> gain,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint column_base = x * params.channels;
    uint base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        float raw16 = float(src[base + c]) * 257.0;
        uint map_index = column_base + c;
        float corrected = (raw16 - dark[map_index]) * gain[map_index];
        float blended = raw16 + params.strength * (corrected - raw16);
        uint quantized = quantize_u16_raw(blended);
        dst[base + c] = uint8_t(quantized >> 8);
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void apply_shading_16(
    ConstantBuffer<ShadingParams> params,
    StructuredBuffer<uint16_t> src,
    RWStructuredBuffer<uint16_t> dst,
    StructuredBuffer<float> dark,
    StructuredBuffer<float> gain,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint column_base = x * params.channels;
    uint base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        float raw16 = float(src[base + c]);
        uint map_index = column_base + c;
        float corrected = (raw16 - dark[map_index]) * gain[map_index];
        float blended = raw16 + params.strength * (corrected - raw16);
        dst[base + c] = uint16_t(quantize_u16_raw(blended));
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void crop_copy_8(
    ConstantBuffer<CropParams> params,
    StructuredBuffer<uint8_t> src,
    RWStructuredBuffer<uint8_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.dst_width * params.dst_height) return;
    uint x = pixel % params.dst_width;
    uint y = pixel / params.dst_width;
    uint source_pixel = (y + params.crop_y) * params.full_width + (x + params.crop_x);
    uint source_base = source_pixel * params.channels;
    uint destination_base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        dst[destination_base + c] = src[source_base + c];
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void crop_copy_16(
    ConstantBuffer<CropParams> params,
    StructuredBuffer<uint16_t> src,
    RWStructuredBuffer<uint16_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.dst_width * params.dst_height) return;
    uint x = pixel % params.dst_width;
    uint y = pixel / params.dst_width;
    uint source_pixel = (y + params.crop_y) * params.full_width + (x + params.crop_x);
    uint source_base = source_pixel * params.channels;
    uint destination_base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        dst[destination_base + c] = src[source_base + c];
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void resize_8(
    ConstantBuffer<ResizeParams> params,
    StructuredBuffer<uint8_t> src,
    RWStructuredBuffer<uint8_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.output_width * params.output_height) return;
    uint x = pixel % params.output_width;
    uint y = pixel / params.output_width;
    uint destination_base = pixel * params.channels;
    if (params.scale_mode == 1u &&
        (x < params.offset_x || x >= params.offset_x + params.content_width ||
         y < params.offset_y || y >= params.offset_y + params.content_height))
    {
        for (uint c = 0; c < params.channels; ++c)
        {
            dst[destination_base + c] = uint8_t(255);
        }
        return;
    }
    float source_x;
    float source_y;
    if (params.scale_mode == 1u)
    {
        source_x = (float(x - params.offset_x) + 0.5) * float(params.source_width) /
                   float(params.content_width) - 0.5;
        source_y = (float(y - params.offset_y) + 0.5) * float(params.source_height) /
                   float(params.content_height) - 0.5;
    }
    else if (params.scale_mode == 2u)
    {
        source_x = params.origin_x + (float(x) + 0.5) * params.visible_width /
                   float(params.output_width) - 0.5;
        source_y = params.origin_y + (float(y) + 0.5) * params.visible_height /
                   float(params.output_height) - 0.5;
    }
    else
    {
        source_x = (float(x) + 0.5) * float(params.source_width) / float(params.output_width) - 0.5;
        source_y = (float(y) + 0.5) * float(params.source_height) / float(params.output_height) - 0.5;
    }
    float clamped_source_x = clamped_tile_coordinate(source_x, params.source_width);
    float clamped_source_y = clamped_tile_coordinate(source_y, params.source_height);
    uint x0 = clamped_tile_index(source_x, params.source_width);
    uint y0 = clamped_tile_index(source_y, params.source_height);
    uint x1 = min(x0 + 1u, params.source_width - 1u);
    uint y1 = min(y0 + 1u, params.source_height - 1u);
    float fx = clamped_source_x - float(x0);
    float fy = clamped_source_y - float(y0);
    for (uint c = 0; c < params.channels; ++c)
    {
        uint p00 = ((params.crop_y + y0) * params.full_width + (params.crop_x + x0)) * params.channels + c;
        uint p10 = ((params.crop_y + y0) * params.full_width + (params.crop_x + x1)) * params.channels + c;
        uint p01 = ((params.crop_y + y1) * params.full_width + (params.crop_x + x0)) * params.channels + c;
        uint p11 = ((params.crop_y + y1) * params.full_width + (params.crop_x + x1)) * params.channels + c;
        float top = unit_from_u8(src[p00]) * (1.0 - fx) + unit_from_u8(src[p10]) * fx;
        float bottom = unit_from_u8(src[p01]) * (1.0 - fx) + unit_from_u8(src[p11]) * fx;
        float value = top * (1.0 - fy) + bottom * fy;
        dst[destination_base + c] = quantize_u8(value);
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void resize_16(
    ConstantBuffer<ResizeParams> params,
    StructuredBuffer<uint16_t> src,
    RWStructuredBuffer<uint16_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.output_width * params.output_height) return;
    uint x = pixel % params.output_width;
    uint y = pixel / params.output_width;
    uint destination_base = pixel * params.channels;
    if (params.scale_mode == 1u &&
        (x < params.offset_x || x >= params.offset_x + params.content_width ||
         y < params.offset_y || y >= params.offset_y + params.content_height))
    {
        for (uint c = 0; c < params.channels; ++c)
        {
            dst[destination_base + c] = uint16_t(65535);
        }
        return;
    }
    float source_x;
    float source_y;
    if (params.scale_mode == 1u)
    {
        source_x = (float(x - params.offset_x) + 0.5) * float(params.source_width) /
                   float(params.content_width) - 0.5;
        source_y = (float(y - params.offset_y) + 0.5) * float(params.source_height) /
                   float(params.content_height) - 0.5;
    }
    else if (params.scale_mode == 2u)
    {
        source_x = params.origin_x + (float(x) + 0.5) * params.visible_width /
                   float(params.output_width) - 0.5;
        source_y = params.origin_y + (float(y) + 0.5) * params.visible_height /
                   float(params.output_height) - 0.5;
    }
    else
    {
        source_x = (float(x) + 0.5) * float(params.source_width) / float(params.output_width) - 0.5;
        source_y = (float(y) + 0.5) * float(params.source_height) / float(params.output_height) - 0.5;
    }
    float clamped_source_x = clamped_tile_coordinate(source_x, params.source_width);
    float clamped_source_y = clamped_tile_coordinate(source_y, params.source_height);
    uint x0 = clamped_tile_index(source_x, params.source_width);
    uint y0 = clamped_tile_index(source_y, params.source_height);
    uint x1 = min(x0 + 1u, params.source_width - 1u);
    uint y1 = min(y0 + 1u, params.source_height - 1u);
    float fx = clamped_source_x - float(x0);
    float fy = clamped_source_y - float(y0);
    for (uint c = 0; c < params.channels; ++c)
    {
        uint p00 = ((params.crop_y + y0) * params.full_width + (params.crop_x + x0)) * params.channels + c;
        uint p10 = ((params.crop_y + y0) * params.full_width + (params.crop_x + x1)) * params.channels + c;
        uint p01 = ((params.crop_y + y1) * params.full_width + (params.crop_x + x0)) * params.channels + c;
        uint p11 = ((params.crop_y + y1) * params.full_width + (params.crop_x + x1)) * params.channels + c;
        float top = unit_from_u16(src[p00]) * (1.0 - fx) + unit_from_u16(src[p10]) * fx;
        float bottom = unit_from_u16(src[p01]) * (1.0 - fx) + unit_from_u16(src[p11]) * fx;
        float value = top * (1.0 - fy) + bottom * fy;
        dst[destination_base + c] = quantize_u16(value);
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void color_matrix_8(
    ConstantBuffer<ColorMatrixParams> params,
    StructuredBuffer<uint8_t> src,
    RWStructuredBuffer<uint8_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint base = pixel * 3u;
    float r = unit_from_u8(src[base]);
    float g = unit_from_u8(src[base + 1u]);
    float b = unit_from_u8(src[base + 2u]);
    dst[base] = quantize_u8(params.c00 * r + params.c01 * g + params.c02 * b);
    dst[base + 1u] = quantize_u8(params.c10 * r + params.c11 * g + params.c12 * b);
    dst[base + 2u] = quantize_u8(params.c20 * r + params.c21 * g + params.c22 * b);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void color_matrix_16(
    ConstantBuffer<ColorMatrixParams> params,
    StructuredBuffer<uint16_t> src,
    RWStructuredBuffer<uint16_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint base = pixel * 3u;
    float r = unit_from_u16(src[base]);
    float g = unit_from_u16(src[base + 1u]);
    float b = unit_from_u16(src[base + 2u]);
    dst[base] = quantize_u16(params.c00 * r + params.c01 * g + params.c02 * b);
    dst[base + 1u] = quantize_u16(params.c10 * r + params.c11 * g + params.c12 * b);
    dst[base + 2u] = quantize_u16(params.c20 * r + params.c21 * g + params.c22 * b);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void color_adjustments_8(
    ConstantBuffer<ColorAdjustmentParams> params,
    StructuredBuffer<uint8_t> src,
    RWStructuredBuffer<uint8_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint base = pixel * params.channels;
    if (params.channels == 3u)
    {
        float r = unit_from_u8(src[base]);
        float g = unit_from_u8(src[base + 1u]);
        float b = unit_from_u8(src[base + 2u]);
        float luma = luma_of(r, g, b);
        float values[3];
        values[0] = r;
        values[1] = g;
        values[2] = b;
        float balances[3];
        balances[0] = params.balance_r;
        balances[1] = params.balance_g;
        balances[2] = params.balance_b;
        for (uint c = 0; c < 3u; ++c)
        {
            float value = values[c] + params.brightness * 0.5;
            value = (value - 0.5) * (1.0 + params.contrast) + 0.5;
            value = luma + (value - luma) * (1.0 + params.saturation) + balances[c] * 0.25;
            dst[base + c] = quantize_u8(value);
        }
    }
    else
    {
        float value = unit_from_u8(src[base]) + params.brightness * 0.5;
        value = (value - 0.5) * (1.0 + params.contrast) + 0.5;
        dst[base] = quantize_u8(value);
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void color_adjustments_16(
    ConstantBuffer<ColorAdjustmentParams> params,
    StructuredBuffer<uint16_t> src,
    RWStructuredBuffer<uint16_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint base = pixel * params.channels;
    if (params.channels == 3u)
    {
        float r = unit_from_u16(src[base]);
        float g = unit_from_u16(src[base + 1u]);
        float b = unit_from_u16(src[base + 2u]);
        float luma = luma_of(r, g, b);
        float values[3];
        values[0] = r;
        values[1] = g;
        values[2] = b;
        float balances[3];
        balances[0] = params.balance_r;
        balances[1] = params.balance_g;
        balances[2] = params.balance_b;
        for (uint c = 0; c < 3u; ++c)
        {
            float value = values[c] + params.brightness * 0.5;
            value = (value - 0.5) * (1.0 + params.contrast) + 0.5;
            value = luma + (value - luma) * (1.0 + params.saturation) + balances[c] * 0.25;
            dst[base + c] = quantize_u16(value);
        }
    }
    else
    {
        float value = unit_from_u16(src[base]) + params.brightness * 0.5;
        value = (value - 0.5) * (1.0 + params.contrast) + 0.5;
        dst[base] = quantize_u16(value);
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void sample_8(
    ConstantBuffer<SampleParams> params,
    StructuredBuffer<uint8_t> src,
    RWStructuredBuffer<uint4> samples,
    uint3 tid : SV_DispatchThreadID)
{
    uint sample_index = dispatch_index(tid);
    uint pixel = sample_index * params.step;
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = (y * params.width + x) * params.channels;
    if (params.channels == 3u)
    {
        samples[sample_index] = uint4(uint(src[base]), uint(src[base + 1u]), uint(src[base + 2u]), 0u);
    }
    else
    {
        samples[sample_index] = uint4(uint(src[base]), 0u, 0u, 0u);
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void sample_16(
    ConstantBuffer<SampleParams> params,
    StructuredBuffer<uint16_t> src,
    RWStructuredBuffer<uint4> samples,
    uint3 tid : SV_DispatchThreadID)
{
    uint sample_index = dispatch_index(tid);
    uint pixel = sample_index * params.step;
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = (y * params.width + x) * params.channels;
    if (params.channels == 3u)
    {
        samples[sample_index] = uint4(uint(src[base]), uint(src[base + 1u]), uint(src[base + 2u]), 0u);
    }
    else
    {
        samples[sample_index] = uint4(uint(src[base]), 0u, 0u, 0u);
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void descreen_8(
    ConstantBuffer<StencilParams> params,
    StructuredBuffer<uint8_t> src,
    RWStructuredBuffer<uint8_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    uint row_stride = params.width * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        uint index = base + c;
        uint median_raw;
        if (x > 0u && y > 0u && x + 1u < params.width && y + 1u < params.height)
        {
            uint channel_stride = params.channels;
            median_raw = median_of_nine_u32(
                uint(src[index - row_stride - channel_stride]),
                uint(src[index - row_stride]),
                uint(src[index - row_stride + channel_stride]),
                uint(src[index - channel_stride]),
                uint(src[index]),
                uint(src[index + channel_stride]),
                uint(src[index + row_stride - channel_stride]),
                uint(src[index + row_stride]),
                uint(src[index + row_stride + channel_stride]));
        }
        else
        {
            uint window[9];
            uint count = 0u;
            for (int dy = -1; dy <= 1; ++dy)
            {
                int sy = int(y) + dy;
                if (sy < 0 || sy >= int(params.height)) continue;
                for (int dx = -1; dx <= 1; ++dx)
                {
                    int sx = int(x) + dx;
                    if (sx < 0 || sx >= int(params.width)) continue;
                    uint source_index = (uint(sy) * params.width + uint(sx)) * params.channels + c;
                    window[count++] = uint(src[source_index]);
                }
            }
            median_raw = median_of_window_u32(window, count);
        }
        float center = unit_from_u8(src[index]);
        float median = unit_from_u8(median_raw);
        dst[index] = quantize_u8(center + params.strength * (median - center));
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void descreen_16(
    ConstantBuffer<StencilParams> params,
    StructuredBuffer<uint16_t> src,
    RWStructuredBuffer<uint16_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    uint row_stride = params.width * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        uint index = base + c;
        uint median_raw;
        if (x > 0u && y > 0u && x + 1u < params.width && y + 1u < params.height)
        {
            uint channel_stride = params.channels;
            median_raw = median_of_nine_u32(
                uint(src[index - row_stride - channel_stride]),
                uint(src[index - row_stride]),
                uint(src[index - row_stride + channel_stride]),
                uint(src[index - channel_stride]),
                uint(src[index]),
                uint(src[index + channel_stride]),
                uint(src[index + row_stride - channel_stride]),
                uint(src[index + row_stride]),
                uint(src[index + row_stride + channel_stride]));
        }
        else
        {
            uint window[9];
            uint count = 0u;
            for (int dy = -1; dy <= 1; ++dy)
            {
                int sy = int(y) + dy;
                if (sy < 0 || sy >= int(params.height)) continue;
                for (int dx = -1; dx <= 1; ++dx)
                {
                    int sx = int(x) + dx;
                    if (sx < 0 || sx >= int(params.width)) continue;
                    uint source_index = (uint(sy) * params.width + uint(sx)) * params.channels + c;
                    window[count++] = uint(src[source_index]);
                }
            }
            median_raw = median_of_window_u32(window, count);
        }
        float center = unit_from_u16(src[index]);
        float median = unit_from_u16(median_raw);
        dst[index] = quantize_u16(center + params.strength * (median - center));
    }
}

[ForceInline]
void accumulate_grain(float neighbor,
                      float center,
                      inout float weighted_sum,
                      inout float weight_total)
{
    float difference = (neighbor - center) / 0.08;
    float weight = 1.0 / (1.0 + difference * difference);
    weighted_sum += weight * neighbor;
    weight_total += weight;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void grain_8(
    ConstantBuffer<StencilParams> params,
    StructuredBuffer<uint8_t> src,
    RWStructuredBuffer<uint8_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    uint row_stride = params.width * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        uint index = base + c;
        float center = unit_from_u8(src[index]);
        float weighted_sum = 0.0;
        float weight_total = 0.0;
        if (x > 0u && y > 0u && x + 1u < params.width && y + 1u < params.height)
        {
            uint channel_stride = params.channels;
            accumulate_grain(unit_from_u8(src[index - row_stride - channel_stride]), center, weighted_sum, weight_total);
            accumulate_grain(unit_from_u8(src[index - row_stride]), center, weighted_sum, weight_total);
            accumulate_grain(unit_from_u8(src[index - row_stride + channel_stride]), center, weighted_sum, weight_total);
            accumulate_grain(unit_from_u8(src[index - channel_stride]), center, weighted_sum, weight_total);
            accumulate_grain(unit_from_u8(src[index]), center, weighted_sum, weight_total);
            accumulate_grain(unit_from_u8(src[index + channel_stride]), center, weighted_sum, weight_total);
            accumulate_grain(unit_from_u8(src[index + row_stride - channel_stride]), center, weighted_sum, weight_total);
            accumulate_grain(unit_from_u8(src[index + row_stride]), center, weighted_sum, weight_total);
            accumulate_grain(unit_from_u8(src[index + row_stride + channel_stride]), center, weighted_sum, weight_total);
        }
        else
        {
            for (int dy = -1; dy <= 1; ++dy)
            {
                int sy = int(y) + dy;
                if (sy < 0 || sy >= int(params.height)) continue;
                for (int dx = -1; dx <= 1; ++dx)
                {
                    int sx = int(x) + dx;
                    if (sx < 0 || sx >= int(params.width)) continue;
                    uint source_index = (uint(sy) * params.width + uint(sx)) * params.channels + c;
                    accumulate_grain(unit_from_u8(src[source_index]), center, weighted_sum, weight_total);
                }
            }
        }
        float filtered = weighted_sum / weight_total;
        dst[index] = quantize_u8(center + params.strength * (filtered - center));
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void grain_16(
    ConstantBuffer<StencilParams> params,
    StructuredBuffer<uint16_t> src,
    RWStructuredBuffer<uint16_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    uint row_stride = params.width * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        uint index = base + c;
        float center = unit_from_u16(src[index]);
        float weighted_sum = 0.0;
        float weight_total = 0.0;
        if (x > 0u && y > 0u && x + 1u < params.width && y + 1u < params.height)
        {
            uint channel_stride = params.channels;
            accumulate_grain(unit_from_u16(src[index - row_stride - channel_stride]), center, weighted_sum, weight_total);
            accumulate_grain(unit_from_u16(src[index - row_stride]), center, weighted_sum, weight_total);
            accumulate_grain(unit_from_u16(src[index - row_stride + channel_stride]), center, weighted_sum, weight_total);
            accumulate_grain(unit_from_u16(src[index - channel_stride]), center, weighted_sum, weight_total);
            accumulate_grain(unit_from_u16(src[index]), center, weighted_sum, weight_total);
            accumulate_grain(unit_from_u16(src[index + channel_stride]), center, weighted_sum, weight_total);
            accumulate_grain(unit_from_u16(src[index + row_stride - channel_stride]), center, weighted_sum, weight_total);
            accumulate_grain(unit_from_u16(src[index + row_stride]), center, weighted_sum, weight_total);
            accumulate_grain(unit_from_u16(src[index + row_stride + channel_stride]), center, weighted_sum, weight_total);
        }
        else
        {
            for (int dy = -1; dy <= 1; ++dy)
            {
                int sy = int(y) + dy;
                if (sy < 0 || sy >= int(params.height)) continue;
                for (int dx = -1; dx <= 1; ++dx)
                {
                    int sx = int(x) + dx;
                    if (sx < 0 || sx >= int(params.width)) continue;
                    uint source_index = (uint(sy) * params.width + uint(sx)) * params.channels + c;
                    accumulate_grain(unit_from_u16(src[source_index]), center, weighted_sum, weight_total);
                }
            }
        }
        float filtered = weighted_sum / weight_total;
        dst[index] = quantize_u16(center + params.strength * (filtered - center));
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void dust_8(
    ConstantBuffer<StencilParams> params,
    StructuredBuffer<uint8_t> src,
    RWStructuredBuffer<uint8_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    uint row_stride = params.width * params.channels;
    float threshold = 0.18 - 0.12 * params.strength;
    for (uint c = 0; c < params.channels; ++c)
    {
        uint index = base + c;
        uint median_raw;
        if (x > 0u && y > 0u && x + 1u < params.width && y + 1u < params.height)
        {
            uint channel_stride = params.channels;
            median_raw = median_of_nine_u32(
                uint(src[index - row_stride - channel_stride]),
                uint(src[index - row_stride]),
                uint(src[index - row_stride + channel_stride]),
                uint(src[index - channel_stride]),
                uint(src[index]),
                uint(src[index + channel_stride]),
                uint(src[index + row_stride - channel_stride]),
                uint(src[index + row_stride]),
                uint(src[index + row_stride + channel_stride]));
        }
        else
        {
            uint window[9];
            uint count = 0u;
            for (int dy = -1; dy <= 1; ++dy)
            {
                int sy = int(y) + dy;
                if (sy < 0 || sy >= int(params.height)) continue;
                for (int dx = -1; dx <= 1; ++dx)
                {
                    int sx = int(x) + dx;
                    if (sx < 0 || sx >= int(params.width)) continue;
                    uint source_index = (uint(sy) * params.width + uint(sx)) * params.channels + c;
                    window[count++] = uint(src[source_index]);
                }
            }
            median_raw = median_of_window_u32(window, count);
        }
        float center = unit_from_u8(src[index]);
        float median = unit_from_u8(median_raw);
        float output = center;
        if (abs(center - median) > threshold)
        {
            output = center + params.strength * (median - center);
        }
        dst[index] = quantize_u8(output);
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void dust_16(
    ConstantBuffer<StencilParams> params,
    StructuredBuffer<uint16_t> src,
    RWStructuredBuffer<uint16_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    uint row_stride = params.width * params.channels;
    float threshold = 0.18 - 0.12 * params.strength;
    for (uint c = 0; c < params.channels; ++c)
    {
        uint index = base + c;
        uint median_raw;
        if (x > 0u && y > 0u && x + 1u < params.width && y + 1u < params.height)
        {
            uint channel_stride = params.channels;
            median_raw = median_of_nine_u32(
                uint(src[index - row_stride - channel_stride]),
                uint(src[index - row_stride]),
                uint(src[index - row_stride + channel_stride]),
                uint(src[index - channel_stride]),
                uint(src[index]),
                uint(src[index + channel_stride]),
                uint(src[index + row_stride - channel_stride]),
                uint(src[index + row_stride]),
                uint(src[index + row_stride + channel_stride]));
        }
        else
        {
            uint window[9];
            uint count = 0u;
            for (int dy = -1; dy <= 1; ++dy)
            {
                int sy = int(y) + dy;
                if (sy < 0 || sy >= int(params.height)) continue;
                for (int dx = -1; dx <= 1; ++dx)
                {
                    int sx = int(x) + dx;
                    if (sx < 0 || sx >= int(params.width)) continue;
                    uint source_index = (uint(sy) * params.width + uint(sx)) * params.channels + c;
                    window[count++] = uint(src[source_index]);
                }
            }
            median_raw = median_of_window_u32(window, count);
        }
        float center = unit_from_u16(src[index]);
        float median = unit_from_u16(median_raw);
        float output = center;
        if (abs(center - median) > threshold)
        {
            output = center + params.strength * (median - center);
        }
        dst[index] = quantize_u16(output);
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void unsharp_horizontal_8(
    ConstantBuffer<UnsharpHorizontalParams> params,
    StructuredBuffer<uint8_t> src,
    RWStructuredBuffer<float> horizontal,
    StructuredBuffer<float> kernel,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        float sum = 0.0;
        for (uint k = 0; k < params.kernel_size; ++k)
        {
            int source_x = clamp(int(x) + int(k) - int(params.half_extent), 0, int(params.width - 1u));
            uint index = (y * params.width + uint(source_x)) * params.channels + c;
            sum += kernel[k] * unit_from_u8(src[index]);
        }
        horizontal[base + c] = sum;
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void unsharp_horizontal_16(
    ConstantBuffer<UnsharpHorizontalParams> params,
    StructuredBuffer<uint16_t> src,
    RWStructuredBuffer<float> horizontal,
    StructuredBuffer<float> kernel,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        float sum = 0.0;
        for (uint k = 0; k < params.kernel_size; ++k)
        {
            int source_x = clamp(int(x) + int(k) - int(params.half_extent), 0, int(params.width - 1u));
            uint index = (y * params.width + uint(source_x)) * params.channels + c;
            sum += kernel[k] * unit_from_u16(src[index]);
        }
        horizontal[base + c] = sum;
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void unsharp_vertical_8(
    ConstantBuffer<UnsharpVerticalParams> params,
    StructuredBuffer<uint8_t> src,
    StructuredBuffer<float> horizontal,
    RWStructuredBuffer<uint8_t> dst,
    StructuredBuffer<float> kernel,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        float blurred = 0.0;
        for (uint k = 0; k < params.kernel_size; ++k)
        {
            int source_y = clamp(int(y) + int(k) - int(params.half_extent), 0, int(params.height - 1u));
            uint index = (uint(source_y) * params.width + x) * params.channels + c;
            blurred += kernel[k] * horizontal[index];
        }
        float center = unit_from_u8(src[base + c]);
        dst[base + c] = quantize_u8(center + params.amount * (center - blurred));
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void unsharp_vertical_16(
    ConstantBuffer<UnsharpVerticalParams> params,
    StructuredBuffer<uint16_t> src,
    StructuredBuffer<float> horizontal,
    RWStructuredBuffer<uint16_t> dst,
    StructuredBuffer<float> kernel,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        float blurred = 0.0;
        for (uint k = 0; k < params.kernel_size; ++k)
        {
            int source_y = clamp(int(y) + int(k) - int(params.half_extent), 0, int(params.height - 1u));
            uint index = (uint(source_y) * params.width + x) * params.channels + c;
            blurred += kernel[k] * horizontal[index];
        }
        float center = unit_from_u16(src[base + c]);
        dst[base + c] = quantize_u16(center + params.amount * (center - blurred));
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void unsharp_horizontal_k7_8(
    ConstantBuffer<UnsharpHorizontalParams> params,
    StructuredBuffer<uint8_t> src,
    RWStructuredBuffer<float> horizontal,
    StructuredBuffer<float> kernel,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        float sum = 0.0;
        for (uint k = 0; k < 7u; ++k)
        {
            int source_x = clamp(int(x) + int(k) - 3, 0, int(params.width - 1u));
            uint index = (y * params.width + uint(source_x)) * params.channels + c;
            sum += kernel[k] * unit_from_u8(src[index]);
        }
        horizontal[base + c] = sum;
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void unsharp_horizontal_k7_16(
    ConstantBuffer<UnsharpHorizontalParams> params,
    StructuredBuffer<uint16_t> src,
    RWStructuredBuffer<float> horizontal,
    StructuredBuffer<float> kernel,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        float sum = 0.0;
        for (uint k = 0; k < 7u; ++k)
        {
            int source_x = clamp(int(x) + int(k) - 3, 0, int(params.width - 1u));
            uint index = (y * params.width + uint(source_x)) * params.channels + c;
            sum += kernel[k] * unit_from_u16(src[index]);
        }
        horizontal[base + c] = sum;
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void unsharp_horizontal_k9_8(
    ConstantBuffer<UnsharpHorizontalParams> params,
    StructuredBuffer<uint8_t> src,
    RWStructuredBuffer<float> horizontal,
    StructuredBuffer<float> kernel,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        float sum = 0.0;
        for (uint k = 0; k < 9u; ++k)
        {
            int source_x = clamp(int(x) + int(k) - 4, 0, int(params.width - 1u));
            uint index = (y * params.width + uint(source_x)) * params.channels + c;
            sum += kernel[k] * unit_from_u8(src[index]);
        }
        horizontal[base + c] = sum;
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void unsharp_horizontal_k9_16(
    ConstantBuffer<UnsharpHorizontalParams> params,
    StructuredBuffer<uint16_t> src,
    RWStructuredBuffer<float> horizontal,
    StructuredBuffer<float> kernel,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        float sum = 0.0;
        for (uint k = 0; k < 9u; ++k)
        {
            int source_x = clamp(int(x) + int(k) - 4, 0, int(params.width - 1u));
            uint index = (y * params.width + uint(source_x)) * params.channels + c;
            sum += kernel[k] * unit_from_u16(src[index]);
        }
        horizontal[base + c] = sum;
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void unsharp_vertical_k7_8(
    ConstantBuffer<UnsharpVerticalParams> params,
    StructuredBuffer<uint8_t> src,
    StructuredBuffer<float> horizontal,
    RWStructuredBuffer<uint8_t> dst,
    StructuredBuffer<float> kernel,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        float blurred = 0.0;
        for (uint k = 0; k < 7u; ++k)
        {
            int source_y = clamp(int(y) + int(k) - 3, 0, int(params.height - 1u));
            uint index = (uint(source_y) * params.width + x) * params.channels + c;
            blurred += kernel[k] * horizontal[index];
        }
        float center = unit_from_u8(src[base + c]);
        dst[base + c] = quantize_u8(center + params.amount * (center - blurred));
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void unsharp_vertical_k7_16(
    ConstantBuffer<UnsharpVerticalParams> params,
    StructuredBuffer<uint16_t> src,
    StructuredBuffer<float> horizontal,
    RWStructuredBuffer<uint16_t> dst,
    StructuredBuffer<float> kernel,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        float blurred = 0.0;
        for (uint k = 0; k < 7u; ++k)
        {
            int source_y = clamp(int(y) + int(k) - 3, 0, int(params.height - 1u));
            uint index = (uint(source_y) * params.width + x) * params.channels + c;
            blurred += kernel[k] * horizontal[index];
        }
        float center = unit_from_u16(src[base + c]);
        dst[base + c] = quantize_u16(center + params.amount * (center - blurred));
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void unsharp_vertical_k9_8(
    ConstantBuffer<UnsharpVerticalParams> params,
    StructuredBuffer<uint8_t> src,
    StructuredBuffer<float> horizontal,
    RWStructuredBuffer<uint8_t> dst,
    StructuredBuffer<float> kernel,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        float blurred = 0.0;
        for (uint k = 0; k < 9u; ++k)
        {
            int source_y = clamp(int(y) + int(k) - 4, 0, int(params.height - 1u));
            uint index = (uint(source_y) * params.width + x) * params.channels + c;
            blurred += kernel[k] * horizontal[index];
        }
        float center = unit_from_u8(src[base + c]);
        dst[base + c] = quantize_u8(center + params.amount * (center - blurred));
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void unsharp_vertical_k9_16(
    ConstantBuffer<UnsharpVerticalParams> params,
    StructuredBuffer<uint16_t> src,
    StructuredBuffer<float> horizontal,
    RWStructuredBuffer<uint16_t> dst,
    StructuredBuffer<float> kernel,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint x = pixel % params.width;
    uint y = pixel / params.width;
    uint base = pixel * params.channels;
    for (uint c = 0; c < params.channels; ++c)
    {
        float blurred = 0.0;
        for (uint k = 0; k < 9u; ++k)
        {
            int source_y = clamp(int(y) + int(k) - 4, 0, int(params.height - 1u));
            uint index = (uint(source_y) * params.width + x) * params.channels + c;
            blurred += kernel[k] * horizontal[index];
        }
        float center = unit_from_u16(src[base + c]);
        dst[base + c] = quantize_u16(center + params.amount * (center - blurred));
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void grayscale_8(
    ConstantBuffer<GrayscaleParams> params,
    StructuredBuffer<uint8_t> src,
    RWStructuredBuffer<uint8_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint base = pixel * 3u;
    uint r = uint(src[base]);
    uint g = uint(src[base + 1u]);
    uint b = uint(src[base + 2u]);
    dst[pixel] = uint8_t((25u * r + 78u * g + 25u * b) >> 7u);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void grayscale_16(
    ConstantBuffer<GrayscaleParams> params,
    StructuredBuffer<uint16_t> src,
    RWStructuredBuffer<uint16_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint pixel = dispatch_index(tid);
    if (pixel >= params.width * params.height) return;
    uint base = pixel * 3u;
    uint r = uint(src[base]);
    uint g = uint(src[base + 1u]);
    uint b = uint(src[base + 2u]);
    dst[pixel] = uint16_t((25u * r + 78u * g + 25u * b) >> 7u);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void binary_ordered_8(
    ConstantBuffer<BinaryParams> params,
    StructuredBuffer<uint8_t> src,
    RWStructuredBuffer<uint8_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint byte_index = dispatch_index(tid);
    if (byte_index >= params.bytes_per_row * params.height) return;
    uint y = byte_index / params.bytes_per_row;
    uint byte_x = byte_index % params.bytes_per_row;
    uint out = 0u;
    for (uint bit = 0; bit < 8u; ++bit)
    {
        uint x = byte_x * 8u + bit;
        if (x >= params.width) break;
        uint base = (y * params.width + x) * params.channels;
        float value = params.channels == 3u
            ? luma_of(unit_from_u8(src[base]), unit_from_u8(src[base + 1u]), unit_from_u8(src[base + 2u]))
            : unit_from_u8(src[base]);
        if (value >= ordered_threshold(x, y))
        {
            out |= (0x80u >> bit);
        }
    }
    dst[byte_index] = uint8_t(out);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void binary_ordered_16(
    ConstantBuffer<BinaryParams> params,
    StructuredBuffer<uint16_t> src,
    RWStructuredBuffer<uint8_t> dst,
    uint3 tid : SV_DispatchThreadID)
{
    uint byte_index = dispatch_index(tid);
    if (byte_index >= params.bytes_per_row * params.height) return;
    uint y = byte_index / params.bytes_per_row;
    uint byte_x = byte_index % params.bytes_per_row;
    uint out = 0u;
    for (uint bit = 0; bit < 8u; ++bit)
    {
        uint x = byte_x * 8u + bit;
        if (x >= params.width) break;
        uint base = (y * params.width + x) * params.channels;
        float value = params.channels == 3u
            ? luma_of(unit_from_u16(src[base]), unit_from_u16(src[base + 1u]), unit_from_u16(src[base + 2u]))
            : unit_from_u16(src[base]);
        if (value >= ordered_threshold(x, y))
        {
            out |= (0x80u >> bit);
        }
    }
    dst[byte_index] = uint8_t(out);
}
