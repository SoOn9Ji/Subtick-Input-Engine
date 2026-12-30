$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dll = Join-Path $root 'build\Release\soon.subtick-input-engine.dll'
$package = Join-Path $root 'build\soon.subtick-input-engine.geode'
$bytes = [IO.File]::ReadAllBytes($dll)
$text = [Text.Encoding]::ASCII.GetString($bytes)
foreach ($marker in @('UIE death hitboxes refresh','UIE early relay polls=','probe_n,probe_wait,probe_later','UIE session recovered','UIE step probe','relay_no_step_presses,relay_later_with_step', 'UIE relay presses:', 'relay_later_no_step', 'UIE active relay:', 'relay_same_frame,relay_later_frame,relay_trace_overflow', 'relay_polls,relay_early_edges', 'UIE level initialized', 'PlayLayer::init', 'GJBaseGameLayer::handleButton', 'PlayerObject::update', 'open,commands,segments,collision_flags,unseparated,ship_state,post_contact,ship_button_v','UIE command peak','Subtick Input Engine 1.0.0 loaded','open_after_step,open_frame_n', 'UIE OpenTick solo',  'conflicting input mod', 'UIE scheduler:', 'scheduler_mode,scheduler_active,scheduler_conflict', 'scheduler_stale_fallbacks,scheduler_invalid_timing_fallbacks', 'scheduler_unprimed_fallbacks,scheduler_invalid_frame_timing_fallbacks', 'scheduler_death_aborts', 'death-aborts=', 'timestamp scheduler is available', 'update intervals n=', 'UIE CSV saved', 'UIE update work', 'UIE input phase:', 'UIE raw input phase:', 'UIE raw-to-game:')) {
    if (-not $text.Contains($marker)) { throw "Missing hook marker: $marker" }
}
foreach ($marker in @('UIE death hitboxes refresh','UIE early relay polls=','probe_n,probe_wait,probe_later','UIE session recovered','UIE step probe','UIE edge timing:', 'callback_hold_error_p95_us', 'late_mean_us,late_max_us')) {
    if (-not $text.Contains($marker)) { throw "Missing consistency marker: $marker" }
}
if (!$text.Contains('megahack_loaded,extrapolation_label,input_conflict_id')) { throw 'Missing display metadata' }
if (!$text.Contains('phase_correction_us')) { throw 'Missing phase metric' }
foreach ($marker in @('UIE death hitboxes refresh','UIE early relay polls=','probe_n,probe_wait,probe_later','UIE session recovered','UIE step probe','DISPLAY/HACK_FRAME_EXTRAPOLATION_PRO','PROFILES_DISABLED','frame_p50_ms,frame_p99_ms')) {
    if (!$text.Contains($marker)) { throw "Missing display detector: $marker" }
}
if (!$text.Contains('UIE InputRelay:') -or !$text.Contains('relay_to_frame_p95_us,phase_recheck_us')) { throw 'InputRelay diagnostics missing' }
if (!$text.Contains('phase_adjustments,deferred_frames')) { throw 'Missing phase monitoring counters' }
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [IO.Compression.ZipFile]::OpenRead($package)
try {
    $metadataEntry = $zip.GetEntry('mod.json')
    if (-not $metadataEntry) { throw 'mod.json missing from package' }
    $metadataReader = [IO.StreamReader]::new($metadataEntry.Open())
    try { $metadata = $metadataReader.ReadToEnd() | ConvertFrom-Json }
    finally { $metadataReader.Dispose() }
    if ($metadata.name -ne 'Subtick Input Engine' -or $metadata.settings.enabled.default -ne $true -or $metadata.settings.'record-session'.default -ne $false) { throw 'Release settings mismatch' }
    if (!$zip.GetEntry('logo.png') -or !$zip.GetEntry('about.md')) { throw 'Release artwork or description missing' }
    if ($metadata.version -ne '1.0.0') { throw "Unexpected package version: $($metadata.version)" }
    if ($metadata.settings.'extrapolation-label') { throw 'Obsolete manual display setting' }
    if (-not $zip.GetEntry('resources/soon.subtick-input-engine/THIRD_PARTY_NOTICES.md')) { throw 'Third-party notice missing from package' }
    if (-not $zip.GetEntry('resources/soon.subtick-input-engine/LICENSE')) { throw 'MIT license missing from package' }
    $entry = $zip.GetEntry('soon.subtick-input-engine.dll')
    if (-not $entry) { throw 'DLL missing from package' }
    $stream = $entry.Open()
    try {
        $sha = [Security.Cryptography.SHA256]::Create()
        try { $actual = [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-', '') }
        finally { $sha.Dispose() }
    } finally { $stream.Dispose() }
    $fileHash = [Security.Cryptography.SHA256]::Create()
    try { $expected = [BitConverter]::ToString($fileHash.ComputeHash($bytes)).Replace('-', '') }
    finally { $fileHash.Dispose() }
    if ($actual -ne $expected) { throw 'Packaged DLL differs from built DLL' }
} finally { $zip.Dispose() }
Write-Output 'Hook markers and packaged DLL verified.'
