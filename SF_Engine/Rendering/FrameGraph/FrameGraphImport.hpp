#pragma once

#include <Rendering/RHI/Images/Image.hpp>

#include "FrameGraph.hpp"

namespace SF::Engine
{
    /// Describes an engine Image (Image2d / Image3d / Cubemap...) as a GraphImage, for FrameGraph::ImportImage
    /// resolve callbacks:
    ///
    ///   graph.ImportImage("skyview_lut", [lut] { return ToGraphImage(*lut->GetTexture()); });
    ///
    /// The image must be in its resting layout (ShaderResource) whenever the graph isn't using it, which is what
    /// the Image classes guarantee.
    [[nodiscard]] inline GraphImage ToGraphImage(const Image &image)
    {
        GraphImage g;
        if (!image.IsValid())
            return g;

        const auto &e = image.GetExtent();
        g.image       = image.GetImage();
        g.view        = image.GetView();
        g.format      = image.GetFormat();
        g.width       = e.x;
        g.height      = e.y;
        g.depth       = e.z;
        g.mipLevels   = image.GetMipLevels();
        g.arrayLayers = image.GetArrayLevels();
        return g;
    }
} // namespace SF::Engine
