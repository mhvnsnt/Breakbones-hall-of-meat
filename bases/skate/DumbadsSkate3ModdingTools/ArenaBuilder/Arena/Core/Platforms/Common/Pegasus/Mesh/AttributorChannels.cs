using System;
using System.Collections.Generic;
using System.Linq;

namespace Arena.Pegasus.Mesh;

//
// Ported verbatim from BlenRose.py ATTRIBUTOR_CHANNELS (scraped from real
// Skate 3 PSGs via psg_material_channel_scraper). Maps an AttributorMaterialName
// (e.g. environmentsimple.default) to the EXACT set of PSG channels its
// engine shader binds.
//
// RenderMaterialDataBuilder uses this to emit precisely the channel set the
// attributor expects  -  instead of trusting whatever channel list happened to be
// in the BlenRose JSON. Previously, any channel the JSON didn't list was simply
// absent and any channel name ArenaBuilder didn't recognise was silently dropped,
// so a mesh could ship a channel layout that didn't match its attributor's shader
// (-> wrong/missing textures, no diagnostic).
//
// The engine resolves channels by their name string, so emission ORDER is not
// load-bearing for binding. CanonicalOrder is chosen so that
// environment.default reproduces the previously hand-coded, stock-matched
// layout byte-for-byte; every other attributor follows the same deterministic order.
//
public static class AttributorChannels
{
    // Channel names that are scalar constants (everything else is a texture channel).
    private static readonly HashSet<string> ScalarNames = new(StringComparer.OrdinalIgnoreCase)
    {
        "detailNormalUVScale", "macroOverlayOpacity", "macroOverlayUVScale",
        "embeddedDecal", "uAnimationSpeed", "vAnimationSpeed",
        // gamePlayDesignate: scalar-constant channel of the dynamicobject.* shaders. Verified present in
        // every stock DMO's dynamicobject.default material (e.g. dmo_boxes/USMailBox), value 0. Was absent
        // from ArenaBuilder -> DMO materials shipped one channel short vs stock.
        "gamePlayDesignate",
    };

    public static bool IsScalar(string channel) => ScalarNames.Contains(channel);

    //
    // Deterministic emission order. Filtering environment.default's set through
    // this yields lightmap, specular, diffuse, normal, detail, detailNormalUVScale,
    // macrooverlay, macroOverlayOpacity, macroOverlayUVScale  -  identical to the prior
    // hand-coded layout.
    //
    private static readonly string[] CanonicalOrder =
    {
        "lightmap", "specular", "diffuse", "normal",
        "detail", "detailNormalUVScale", "gamePlayDesignate",
        "macrooverlay", "macroOverlayOpacity", "macroOverlayUVScale",
        "environment", "decal", "embeddedDecal",
        "transparent", "noise",
        "uAnimationSpeed", "vAnimationSpeed",
    };

    //
    // Default scalar values. UV-scale scalars (detailNormalUVScale, macroOverlayUVScale) are
    // hardcoded to 1.0 (no tiling multiplier) per project decision; opacity/embeddedDecal full.
    //
    public static float ScalarDefault(string scalar) => scalar.ToLowerInvariant() switch
    {
        "detailnormaluvscale" => 1.0f,
        "macrooverlayopacity" => 1.0f,
        "macrooverlayuvscale" => 1.0f,
        "embeddeddecal" => 1.0f,
        _ => 0.0f, // uAnimationSpeed / vAnimationSpeed: no scroll unless authored
    };

    private static string[] Order(params string[] channels) =>
        channels.OrderBy(c =>
        {
            int i = Array.FindIndex(CanonicalOrder, x => string.Equals(x, c, StringComparison.OrdinalIgnoreCase));
            return i < 0 ? int.MaxValue : i;
        }).ToArray();

    private static readonly Dictionary<string, string[]> Table = new(StringComparer.OrdinalIgnoreCase)
    {
        ["advertisement.default"] = Order("diffuse", "lightmap"),
        ["animated.default"] = Order("diffuse", "lightmap", "noise", "transparent"),
        ["animated.flag"] = Order("diffuse", "lightmap", "noise", "transparent"),
        ["animated.shrub"] = Order("diffuse", "lightmap", "noise", "transparent"),
        ["animated.tree"] = Order("diffuse", "lightmap", "noise", "transparent"),
        ["dynamicobject.alphatest"] = Order("diffuse", "detail", "normal", "specular", "transparent", "detailNormalUVScale", "gamePlayDesignate"),
        ["dynamicobject.default"] = Order("diffuse", "detail", "normal", "specular", "detailNormalUVScale", "gamePlayDesignate"),
        ["environment.decal"] = Order("diffuse", "lightmap", "specular", "normal", "detail", "macrooverlay", "environment", "decal", "detailNormalUVScale", "macroOverlayOpacity", "macroOverlayUVScale", "embeddedDecal"),
        ["environment.decal2"] = Order("diffuse", "lightmap", "specular", "normal", "detail", "macrooverlay", "environment", "decal", "detailNormalUVScale", "macroOverlayOpacity", "macroOverlayUVScale", "embeddedDecal"),
        ["environment.decal_simple"] = Order("diffuse", "lightmap", "specular", "normal", "environment", "decal", "embeddedDecal"),
        ["environment.decal_tileable"] = Order("diffuse", "lightmap", "specular", "normal", "detail", "macrooverlay", "environment", "decal", "detailNormalUVScale", "macroOverlayOpacity", "macroOverlayUVScale", "embeddedDecal"),
        ["environment.decal_tileable_simple"] = Order("diffuse", "lightmap", "specular", "normal", "environment", "decal", "embeddedDecal"),
        ["environment.default"] = Order("diffuse", "lightmap", "specular", "normal", "detail", "macrooverlay", "detailNormalUVScale", "macroOverlayOpacity", "macroOverlayUVScale"),
        ["environment.reflective"] = Order("diffuse", "lightmap", "specular", "normal", "detail", "macrooverlay", "environment", "detailNormalUVScale", "macroOverlayOpacity", "macroOverlayUVScale"),
        ["environment.reflective_simple"] = Order("diffuse", "lightmap", "specular", "normal", "environment"),
        ["environment.reflective_trans"] = Order("diffuse", "lightmap", "specular", "normal", "detail", "transparent", "environment", "detailNormalUVScale"),
        ["environment.transparent"] = Order("diffuse", "lightmap", "specular", "transparent"),
        ["environmentsimple.alphatest"] = Order("diffuse", "lightmap", "transparent"),
        ["environmentsimple.default"] = Order("diffuse", "lightmap", "specular", "normal"),
        ["environmentsimple.diffuse"] = Order("diffuse", "lightmap"),
        ["incandescent.backlituvscroll"] = Order("diffuse", "lightmap", "uAnimationSpeed", "vAnimationSpeed"),
        ["incandescent.default"] = Order("diffuse"),
        ["incandescent.transparent"] = Order("diffuse"),
        ["incandescent.videoscreen"] = Order("diffuse"),
        ["model_default"] = Array.Empty<string>(),
        ["ocean.default"] = Order("diffuse", "lightmap", "normal", "macrooverlay", "environment", "macroOverlayUVScale"),
        ["proxyworld.default"] = Order("diffuse"),
        ["tree.default"] = Order("diffuse", "lightmap", "transparent"),
        ["water.default"] = Order("diffuse", "lightmap", "specular", "normal", "environment"),
        ["water.flowing"] = Order("diffuse", "lightmap", "specular", "normal", "environment"),
    };

    //
    // Ordered channel names (textures + scalars) the attributor's shader binds, or
    // null when the attributor isn't in the table (caller keeps legacy behavior).
    //
    public static IReadOnlyList<string>? Get(string? attributor) =>
        !string.IsNullOrWhiteSpace(attributor) && Table.TryGetValue(attributor!, out var channels)
            ? channels
            : null;
}
