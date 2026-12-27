#include "hw/nv2a_pgraph_surface.h"

#include <cstring>

namespace cxbx::nv2a
{

void ImageBlitState::SetSurfacesMethod(std::uint32_t method, std::uint32_t data) noexcept
{
    switch(method)
    {
        case 0x0184: source.dma = data; break;
        case 0x0188: destination.dma = data; break;
        case 0x0300: format = data; break;
        case 0x0304:
            source.pitch = data & 0xFFFFu;
            destination.pitch = data >> 16u;
            break;
        case 0x0308: source.offset = data; break;
        case 0x030C: destination.offset = data; break;
    }
}

bool ImageBlitState::SetBlitMethod(std::uint32_t method, std::uint32_t data) noexcept
{
    switch(method)
    {
        case 0x02FC: operation = data; break;
        case 0x0300: source.point = data; break;
        case 0x0304: destination.point = data; break;
        case 0x0308:
            // Only SRCCOPY on LE_A8R8G8B8 has a raw four-byte copy contract here.
            return operation == 3 && format == 0x0A;
    }
    return false;
}

BlitSpan ResolveBlitSpan(const BlitSurface& surface, std::uint32_t base,
                         std::uint32_t rowBytes, std::uint32_t height,
                         std::uint32_t dmaLimit) noexcept
{
    const auto xBytes = (surface.point & 0xFFFFu) * 4u;
    const auto y = surface.point >> 16u;
    if(rowBytes == 0 || height == 0 || xBytes > surface.pitch ||
       rowBytes > surface.pitch - xBytes)
    {
        return {};
    }
    const std::uint64_t pitch = surface.pitch;
    const auto start = std::uint64_t{ base } + surface.offset + y * pitch + xBytes;
    const auto size = (height - 1) * pitch + rowBytes;
    if(size > UINT32_MAX || start + size > (1ull << 32u) ||
       start - base + size - 1 > dmaLimit)
    {
        return {};
    }
    return { static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(size) };
}

bool CopyBlitRows(std::span<const std::uint8_t> source,
                  std::span<std::uint8_t> destination,
                  std::uint32_t sourcePitch, std::uint32_t destinationPitch,
                  std::uint32_t rowBytes, std::uint32_t height) noexcept
{
    if(height == 0 || rowBytes == 0 || rowBytes > sourcePitch || rowBytes > destinationPitch)
    {
        return false;
    }
    const std::uint64_t lastRow = height - 1;
    const auto sourceSize = lastRow * sourcePitch + rowBytes;
    const auto destinationSize = lastRow * destinationPitch + rowBytes;
    if(sourceSize > source.size() || destinationSize > destination.size())
    {
        return false;
    }
    if(sourcePitch == rowBytes && destinationPitch == rowBytes)
    {
        std::memmove(destination.data(), source.data(), static_cast<std::size_t>(sourceSize));
        return true;
    }

    const auto src = reinterpret_cast<std::uintptr_t>(source.data());
    const auto dst = reinterpret_cast<std::uintptr_t>(destination.data());
    const bool overlap = dst >= src ? dst - src < sourceSize : src - dst < destinationSize;
    // Overlap with different strides can require staging a whole rectangle.
    if(overlap && sourcePitch != destinationPitch)
    {
        return false;
    }
    for(std::uint32_t i = 0; i < height; ++i)
    {
        const auto row = overlap && dst > src ? height - 1 - i : i;
        std::memmove(destination.data() + row * destinationPitch,
                     source.data() + row * sourcePitch, rowBytes);
    }
    return true;
}

PgraphSurfaceStep ApplyPgraphSurfaceMethod(
    PgraphSurfaceState& state, std::uint32_t method,
    std::uint32_t data) noexcept
{
    switch(method)
    {
        case PgraphSurfaceMethod::SetContextDmaColor:
            state.contextDmaColor = data;
            break;
        case PgraphSurfaceMethod::SetContextDmaZeta:
            state.contextDmaZeta = data;
            break;
        case PgraphSurfaceMethod::SetSurfaceClipHorizontal:
            state.clipX = data & 0xFFFFu;
            state.clipWidth = (data >> 16u) & 0xFFFFu;
            break;
        case PgraphSurfaceMethod::SetSurfaceClipVertical:
            state.clipY = data & 0xFFFFu;
            state.clipHeight = (data >> 16u) & 0xFFFFu;
            break;
        case PgraphSurfaceMethod::SetSurfaceFormat:
            state.format = data;
            state.zetaFormat = (data >> 4u) & 0x0Fu;
            break;
        case PgraphSurfaceMethod::SetSurfacePitch:
            state.colorPitch = data & 0xFFFFu;
            state.zetaPitch = (data >> 16u) & 0xFFFFu;
            break;
        case PgraphSurfaceMethod::SetSurfaceColorOffset:
            state.colorOffset = data;
            break;
        case PgraphSurfaceMethod::SetSurfaceZetaOffset:
            state.zetaOffset = data;
            break;
        case PgraphSurfaceMethod::SetZStencilClearValue:
            state.zStencilClearValue = data;
            break;
        case PgraphSurfaceMethod::SetColorClearValue:
            state.colorClearValue = data;
            break;
        case PgraphSurfaceMethod::ClearSurface:
            return { PgraphSurfaceStepKind::ClearSurface, data };
        case PgraphSurfaceMethod::SetClearRectHorizontal:
            state.clearRectHorizontal = data;
            break;
        case PgraphSurfaceMethod::SetClearRectVertical:
            state.clearRectVertical = data;
            break;
        default:
            return { PgraphSurfaceStepKind::Unhandled };
    }

    return { PgraphSurfaceStepKind::StateUpdate };
}

} // namespace cxbx::nv2a
