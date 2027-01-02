#pragma once

#include <mln/renderer/sources/render_tile_source.hpp>
#include <mln/style/sources/tile_source_impl.hpp>

#include <optional>
#include <unordered_map>

namespace mln {

class RenderRasterDEMSource final : public RenderTileSetSource {
public:
    explicit RenderRasterDEMSource(Immutable<style::TileSource::Impl>, const TaggedScheduler&);

    std::unordered_map<std::string, std::vector<Feature>> queryRenderedFeatures(
        const ScreenLineString& geometry,
        const TransformState& transformState,
        const std::unordered_map<std::string, const RenderLayer*>& layers,
        const RenderedQueryOptions& options,
        const GlobalStateMap* globalState,
        const mat4& projMatrix) const override;

    std::vector<Feature> querySourceFeatures(const SourceQueryOptions&, const GlobalStateMap*) const override;

    uint16_t getTileSize() const override;

    std::optional<Range<double>> getKnownElevationRange(const CanonicalTileID&) const override;

private:
    // RenderTileSetSource overrides
    void updateInternal(const Tileset&,
                        const std::vector<Immutable<style::LayerProperties>>&,
                        bool needsRendering,
                        bool needsRelayout,
                        const TileParameters&) override;
    const std::optional<Tileset>& getTileset() const override;

    const style::TileSource::Impl& impl() const;

    void onTileChanged(Tile&) override;

    /// The heights of every tile loaded since the tileset was set, kept after the tile is dropped. The tile cover is chosen
    /// by these heights and decides which tiles are kept: were a height forgotten with its tile, a tile judged out of view by
    /// it would be asked for again the next frame, dropped again once its parent stood in for it, and so on for ever.
    std::unordered_map<CanonicalTileID, Range<double>> knownElevation;
    std::optional<Tileset> knownElevationTileset;
};

} // namespace mln
