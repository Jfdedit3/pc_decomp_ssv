/* Transfer copies return storage texels, not RGBA8. Preserve floating-point
 * values (including HDR > 1) and apply the image's logical channel mapping. */
static int readback_texel(VkFormat format, const uint8_t *in, VkComponentMapping swizzle, float out[4])
{
    float rgba[4] = {0, 0, 0, 1};
    switch (format) {
    case VK_FORMAT_R8_UNORM:
        rgba[0] = in[0] / 255.0f; break;
    case VK_FORMAT_R8G8_UNORM:
        rgba[0] = in[0] / 255.0f; rgba[1] = in[1] / 255.0f; break;
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB:
        for (unsigned c = 0; c < 4; ++c) rgba[c] = in[c] / 255.0f;
        break;
    case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_B8G8R8A8_SRGB:
        rgba[0] = in[2] / 255.0f; rgba[1] = in[1] / 255.0f;
        rgba[2] = in[0] / 255.0f; rgba[3] = in[3] / 255.0f; break;
    case VK_FORMAT_R5G6B5_UNORM_PACK16: {
        uint16_t bits; memcpy(&bits, in, sizeof bits);
        rgba[0] = ((bits >> 11) & 31) / 31.0f;
        rgba[1] = ((bits >> 5) & 63) / 63.0f; rgba[2] = (bits & 31) / 31.0f; break;
    }
    case VK_FORMAT_R16_SFLOAT: case VK_FORMAT_R16G16B16A16_SFLOAT: {
        unsigned n = format == VK_FORMAT_R16_SFLOAT ? 1 : 4;
        for (unsigned c = 0; c < n; ++c) {
            uint16_t h; memcpy(&h, in + c * 2, sizeof h); rgba[c] = half_to_float(h);
        }
        break;
    }
    case VK_FORMAT_R32_SFLOAT: case VK_FORMAT_R32G32_SFLOAT: case VK_FORMAT_R32G32B32A32_SFLOAT: {
        unsigned n = format == VK_FORMAT_R32_SFLOAT ? 1 : format == VK_FORMAT_R32G32_SFLOAT ? 2 : 4;
        memcpy(rgba, in, n * sizeof(float)); break;
    }
    default: return 0;
    }
    VkComponentSwizzle channels[4] = {swizzle.r, swizzle.g, swizzle.b, swizzle.a};
    for (unsigned c = 0; c < 4; ++c) {
        VkComponentSwizzle ch = channels[c];
        if (ch == VK_COMPONENT_SWIZZLE_IDENTITY) out[c] = rgba[c];
        else if (ch == VK_COMPONENT_SWIZZLE_ZERO) out[c] = 0;
        else if (ch == VK_COMPONENT_SWIZZLE_ONE) out[c] = 1;
        else out[c] = rgba[ch - VK_COMPONENT_SWIZZLE_R];
    }
    return 1;
}
