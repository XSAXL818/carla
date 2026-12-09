# The low-quality launch settings for this project, in one place.
#
# Docs/LOW-QUALITY-LAUNCH.md is the human-readable definition of these
# values; this file is the machine-readable copy of the same list. Every
# launcher that starts the engine dot-sources it, so the list cannot drift
# between scripts -- the document used to have to say "change here and you
# must change there", which is exactly how a list drifts.
#
# The values are the ones the document lists: every scalability group at 0,
# Lumen off, virtual shadow maps off, no anti-aliasing, no SSR, no ambient
# occlusion, no bloom, no motion blur, no depth of field.
#
# The engine takes them through -ExecCmds, and that argument has to reach it
# as ONE quoted string. A cvar list that is split across arguments silently
# applies only the first cvar (see the document's "PIE 的三个坑").
function Get-PlatformQualityCmds {
    param(
        # r.ScreenPercentage: the render resolution relative to the window.
        # The cockpit's own artwork is scaled by Slate and not by this, so a
        # lower percentage only softens the 3D band in the middle.
        [int]$Screen = 70,

        # The frame-rate overlay (stat fps / stat unit). It is drawn over the
        # image, so it contaminates screenshots -- opt-in, never default.
        [switch]$ShowFps,

        # Cap the frame rate (t.MaxFPS 30).
        [switch]$CapFps
    )

    $cmds = @(
        'sg.ViewDistanceQuality 0',
        'sg.ShadowQuality 0',
        'sg.PostProcessQuality 0',
        'sg.TextureQuality 0',
        'sg.EffectsQuality 0',
        'sg.FoliageQuality 0',
        'sg.ShadingQuality 0',
        'sg.AntiAliasingQuality 0',
        'r.DynamicGlobalIlluminationMethod 0',   # no Lumen GI
        'r.ReflectionMethod 0',                  # no Lumen reflections
        'r.Shadow.Virtual.Enable 0',             # no virtual shadow maps
        'r.AntiAliasingMethod 0',
        'r.SSR.Quality 0',
        'r.AmbientOcclusionLevels 0',
        'r.BloomQuality 0',
        'r.MotionBlurQuality 0',
        'r.DepthOfFieldQuality 0',
        "r.ScreenPercentage $Screen"
    )
    if ($CapFps) { $cmds += 't.MaxFPS 30' }
    if ($ShowFps) { $cmds += 'stat fps'; $cmds += 'stat unit' }
    return $cmds
}
