param(
    [Parameter(Mandatory)][string]$Results,
    [Parameter(Mandatory)][string]$Output
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms.DataVisualization

$cases = @('A1', 'A3', 'A5', 'A7', 'A10')
$scenarios = @('none', 'low', 'high')
$rows = @(Import-Csv -LiteralPath $Results)
if ($rows.Count -ne 75) { throw 'Expected the 75 runs from --failures.' }
$means = @{}
foreach ($case in $cases) {
    foreach ($scenario in $scenarios) {
        $matching = @($rows | Where-Object { $_.case -eq $case -and $_.failure_scenario -eq $scenario })
        if ($matching.Count -ne 5 -or @($matching.seed | Sort-Object -Unique).Count -ne 5) {
            throw "Expected five distinct seeds for $case / $scenario."
        }
        $means["$case/$scenario"] = ($matching | Measure-Object -Property throughput_per_100_steps -Average).Average
    }
    if ($means["$case/none"] -le 0) { throw "Cannot compute relative throughput for $case with zero baseline." }
}

$outputPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
if ((Resolve-Path -LiteralPath $Results).Path -eq $outputPath) { throw 'The PNG must have its own path.' }

$chart = [System.Windows.Forms.DataVisualization.Charting.Chart]::new()
$chart.Width = 1680
$chart.Height = 850
$ink = [System.Drawing.ColorTranslator]::FromHtml('#18283b')
$muted = [System.Drawing.ColorTranslator]::FromHtml('#53657a')
$grid = [System.Drawing.ColorTranslator]::FromHtml('#e2e9f0')
$palette = @{
    none = [System.Drawing.ColorTranslator]::FromHtml('#3b526d')
    low = [System.Drawing.ColorTranslator]::FromHtml('#007f73')
    high = [System.Drawing.ColorTranslator]::FromHtml('#bd561d')
}
$legendLabels = @{none = '无故障'; low = '低故障'; high = '高故障'}
$fontFamily = 'Microsoft YaHei UI'

function Add-Caption($Text, $Size, $Bold, $Color, $X, $Y, $Width, $Height) {
    $caption = [System.Windows.Forms.DataVisualization.Charting.Title]::new($Text)
    $style = if ($Bold) { [System.Drawing.FontStyle]::Bold } else { [System.Drawing.FontStyle]::Regular }
    $caption.Font = [System.Drawing.Font]::new($fontFamily, $Size, $style)
    $caption.ForeColor = $Color
    $caption.Position = [System.Windows.Forms.DataVisualization.Charting.ElementPosition]::new($X, $Y, $Width, $Height)
    $caption.Alignment = 'MiddleLeft'
    $chart.Titles.Add($caption)
}

function Add-Area($Name, $Left, $Unit) {
    $area = [System.Windows.Forms.DataVisualization.Charting.ChartArea]::new($Name)
    $area.Position = [System.Windows.Forms.DataVisualization.Charting.ElementPosition]::new($Left, 26, 45, 59)
    $area.BackColor = [System.Drawing.Color]::White
    $area.AxisX.Minimum = 0.5
    $area.AxisX.Maximum = 5.5
    $area.AxisX.Interval = 1
    $area.AxisX.MajorGrid.Enabled = $false
    $area.AxisX.MajorTickMark.Enabled = $false
    $area.AxisY.MajorGrid.LineColor = $grid
    $area.AxisY.MajorTickMark.Enabled = $false
    $area.AxisY.LabelStyle.Format = '0;0;0'
    $area.AxisY.Title = $Unit
    $area.AxisY.TitleFont = [System.Drawing.Font]::new($fontFamily, 13)
    foreach ($axis in @($area.AxisX, $area.AxisY)) {
        $axis.LineColor = $muted
        $axis.LabelStyle.Font = [System.Drawing.Font]::new($fontFamily, 13)
        $axis.LabelStyle.ForeColor = $ink
    }
    for ($i = 0; $i -lt $cases.Count; $i++) {
        [void]$area.AxisX.CustomLabels.Add($i + 0.5, $i + 1.5, $cases[$i])
    }
    $chart.ChartAreas.Add($area)
    return $area
}

try {
    $chart.BackColor = [System.Drawing.Color]::White
    Add-Caption '移动失败下的路由吞吐量' 29 $true $ink 5 3 90 8
    Add-Caption '固定障碍和任务输入，同一 Router 在三种故障条件下的仿真结果' 14 $false $muted 5 11 90 5
    Add-Caption '每 100 步完成的任务数' 18 $true $ink 5 21 42 5
    Add-Caption '相对无故障的吞吐保留率' 18 $true $ink 52 21 44 5
    Add-Caption '每个数据点为 5 套固定输入的均值。每套运行 500 个控制步。右图虚线为各场景的无故障基准。' 13 $false $muted 5 90 90 5

    $legend = [System.Windows.Forms.DataVisualization.Charting.Legend]::new('Modes')
    $legend.Position = [System.Windows.Forms.DataVisualization.Charting.ElementPosition]::new(64, 11, 31, 6)
    $legend.LegendStyle = 'Row'
    $legend.Font = [System.Drawing.Font]::new($fontFamily, 13)
    $legend.ForeColor = $ink
    $chart.Legends.Add($legend)

    $absolute = Add-Area 'Absolute' 4 '完成任务数'
    $absolute.AxisY.Minimum = 0
    $absolute.AxisY.Interval = 30
    $highest = ($means.Values | Measure-Object -Maximum).Maximum
    $absolute.AxisY.Maximum = 30 * [Math]::Ceiling(($highest + 5) / 30)

    $relative = Add-Area 'Relative' 51 '吞吐保留率（%）'
    $rates = foreach ($case in $cases) {
        foreach ($scenario in $scenarios) { 100 * $means["$case/$scenario"] / $means["$case/none"] }
    }
    $extrema = $rates | Measure-Object -Minimum -Maximum
    $relative.AxisY.Minimum = [Math]::Max(0, 10 * [Math]::Floor(($extrema.Minimum - 5) / 10))
    $relative.AxisY.Maximum = 10 * [Math]::Ceiling(($extrema.Maximum + 5) / 10)
    $relative.AxisY.Interval = if ($relative.AxisY.Maximum - $relative.AxisY.Minimum -le 80) { 10 } else { 20 }

    foreach ($scenario in $scenarios) {
        $columns = [System.Windows.Forms.DataVisualization.Charting.Series]::new("absolute_$scenario")
        $columns.ChartArea = $absolute.Name
        $columns.ChartType = 'Column'
        $columns.LegendText = $legendLabels[$scenario]
        $columns.Color = $palette[$scenario]
        $columns['PointWidth'] = '0.76'

        $line = [System.Windows.Forms.DataVisualization.Charting.Series]::new("relative_$scenario")
        $line.ChartArea = $relative.Name
        $line.ChartType = 'Line'
        $line.Color = $palette[$scenario]
        $line.BorderWidth = 3
        $line.IsVisibleInLegend = $false
        if ($scenario -eq 'none') { $line.BorderDashStyle = 'Dash' }
        else {
            $line.MarkerStyle = if ($scenario -eq 'low') { 'Circle' } else { 'Diamond' }
            $line.MarkerSize = 10
        }

        for ($i = 0; $i -lt $cases.Count; $i++) {
            $case = $cases[$i]
            $average = $means["$case/$scenario"]
            [void]$columns.Points.AddXY(($i + 1), $average)
            [void]$line.Points.AddXY(($i + 1), (100 * $average / $means["$case/none"]))
        }
        $chart.Series.Add($columns)
        $chart.Series.Add($line)
    }
    $chart.SaveImage($outputPath, [System.Windows.Forms.DataVisualization.Charting.ChartImageFormat]::Png)
} finally {
    $chart.Dispose()
}
