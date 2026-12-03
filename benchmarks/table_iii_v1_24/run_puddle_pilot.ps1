param(
    [Parameter(Mandatory)][string]$PuddleCheckout,
    [Parameter(Mandatory)][string]$Trace,
    [string]$Cargo = 'cargo',
    [ValidateSet('default', 'near-inlets', 'fixed-agitate', 'both-fixed')][string]$Placement = 'default',
    [string]$Scenario = (Join-Path $PSScriptRoot 'scenario1.txt')
)

$ErrorActionPreference = 'Stop'
$upstreamRevision = 'a298abc15d8dd2215477ad171f830c04f3314e1f'
$remote = 'https://github.com/uwmisl/puddle.git'
$checkout = (Resolve-Path -LiteralPath $PuddleCheckout).Path
$tracePath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Trace)
$fixture = (Resolve-Path -LiteralPath $Scenario).Path
$cargoCommand = (Get-Command $Cargo -CommandType Application -ErrorAction Stop).Source
$revision = & git -c "safe.directory=$($checkout.Replace('\','/'))" -C $checkout rev-parse HEAD
if ($LASTEXITCODE -ne 0 -or $revision -ne $upstreamRevision) {
    throw "The pilot uses $remote at $upstreamRevision."
}

$core = Join-Path $checkout 'puddle-core'
$parent = (Get-Item -LiteralPath (Split-Path -Parent $checkout)).FullName
$stage = New-Item -ItemType Directory -Path (Join-Path $parent ('puddle-core-run-' + [Guid]::NewGuid().ToString('N')))
$exampleArgs = @($fixture, $tracePath)
if ($Placement -ne 'default') { $exampleArgs += $Placement }
Push-Location -LiteralPath $stage.FullName
try {
    $examples = New-Item -ItemType Directory -Path (Join-Path $stage.FullName 'examples')
    $examplePath = Join-Path $examples.FullName 'table_iii_scenario1.rs'
    Copy-Item -LiteralPath (Join-Path $core 'Cargo.toml'),(Join-Path $core 'src') -Destination $stage.FullName -Recurse
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'puddle.Cargo.lock') -Destination (Join-Path $stage.FullName 'Cargo.lock')
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'puddle_pilot.rs') -Destination $examplePath
    & $cargoCommand run --locked --release --target-dir (Join-Path $parent 'puddle-build') `
        --example table_iii_scenario1 -- @exampleArgs
    if ($LASTEXITCODE -ne 0) { throw "Puddle exited with code $LASTEXITCODE." }
} finally {
    Pop-Location
    if ((Split-Path -Parent $stage.FullName) -eq $parent -and $stage.Name.StartsWith('puddle-core-run-')) {
        Remove-Item -LiteralPath $stage.FullName -Recurse -Force
    }
}
