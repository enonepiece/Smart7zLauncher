<#
.SYNOPSIS
    Generates modern Windows 11 Fluent multi-resolution icons (.ico) for
    Smart7zLauncher and each supported archive format (ZIP, 7Z, RAR, TAR, GZ,
    XZ, BZ2, ISO, 001), and updates Sparse Package PNG assets.
#>
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$RootDir = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$LauncherAssetsDir = Join-Path $RootDir 'src\LauncherCpp\Assets'
$FormatIconsDir = Join-Path $LauncherAssetsDir 'Icons'
$PackageAssetsDir = Join-Path $RootDir 'packaging\Assets'
New-Item -ItemType Directory -Force -Path $LauncherAssetsDir, $FormatIconsDir, $PackageAssetsDir | Out-Null

function New-RoundedRectPath([float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = $r * 2
    if ($d -gt $w) { $d = $w }
    if ($d -gt $h) { $d = $h }
    if ($d -le 0) {
        $path.AddRectangle([System.Drawing.RectangleF]::new($x, $y, $w, $h))
        return $path
    }
    $path.AddArc($x, $y, $d, $d, 180, 90)
    $path.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $path.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $path.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $path.CloseFigure()
    return $path
}

function Render-FluentArchiveBitmap(
    [int]$size,
    [string]$label,
    [System.Drawing.Color]$cTop,
    [System.Drawing.Color]$cMid,
    [System.Drawing.Color]$cBot,
    [System.Drawing.Color]$badgeTop,
    [System.Drawing.Color]$badgeBot,
    [System.Drawing.Color]$badgeBorder
) {
    $bmp = New-Object System.Drawing.Bitmap($size, $size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::AntiAlias
    $g.Clear([System.Drawing.Color]::Transparent)

    $s = $size / 256.0

    # Soft drop shadow
    if ($size -ge 24) {
        $shadowPath = New-RoundedRectPath (12 * $s) (18 * $s) (232 * $s) (232 * $s) (52 * $s)
        $shadowBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(46, 10, 20, 40))
        $g.FillPath($shadowBrush, $shadowPath)
        $shadowBrush.Dispose(); $shadowPath.Dispose()
    }

    # Main rounded squircle body with 3-stop gradient (tight margin for crisp Start Menu scaling)
    $bodyX = 12 * $s
    $bodyY = 10 * $s
    $bodyW = 232 * $s
    $bodyH = 232 * $s
    $bodyR = 52 * $s
    $bodyPath = New-RoundedRectPath $bodyX $bodyY $bodyW $bodyH $bodyR

    $gradBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        [System.Drawing.PointF]::new($bodyX, $bodyY),
        [System.Drawing.PointF]::new($bodyX + $bodyW, $bodyY + $bodyH),
        $cTop,
        $cBot
    )
    $blend = New-Object System.Drawing.Drawing2D.ColorBlend
    $blend.Colors = @($cTop, $cMid, $cBot)
    $blend.Positions = @(0.0, 0.52, 1.0)
    $gradBrush.InterpolationColors = $blend
    $g.FillPath($gradBrush, $bodyPath)
    $gradBrush.Dispose()

    # Subtle top glass sheen clipped to body (TileFlipXY prevents 1px bottom wrap seam)
    $g.SetClip($bodyPath)
    $sheenH = $bodyH * 0.48
    $sheenRect = [System.Drawing.RectangleF]::new($bodyX, $bodyY, $bodyW, $sheenH)
    $sheenBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        [System.Drawing.PointF]::new($bodyX, $bodyY),
        [System.Drawing.PointF]::new($bodyX, $bodyY + $sheenH),
        [System.Drawing.Color]::FromArgb(62, 255, 255, 255),
        [System.Drawing.Color]::FromArgb(0, 255, 255, 255)
    )
    $sheenBrush.WrapMode = [System.Drawing.Drawing2D.WrapMode]::TileFlipXY
    $g.FillRectangle($sheenBrush, $sheenRect)
    $sheenBrush.Dispose()
    $g.ResetClip()

    # Subtle outer/inner highlight border
    $borderPen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(115, 255, 255, 255), [Math]::Max(1.0, 2.2 * $s))
    $g.DrawPath($borderPen, $bodyPath)
    $borderPen.Dispose()
    $bodyPath.Dispose()

    # Zipper track (centered slightly left for balanced badge composition)
    $zipCenterX = 98 * $s
    $trackW = [Math]::Max(2.0, 8 * $s)
    $trackBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(96, 0, 0, 0))
    $g.FillRectangle($trackBrush, $zipCenterX - ($trackW / 2), 10 * $s, $trackW, 186 * $s)
    $trackBrush.Dispose()

    # Metallic silver zipper teeth (bolder 6-tooth rhythm for razor-sharp small-size legibility)
    $toothW = 20 * $s
    $toothH = [Math]::Max(2.0, 12 * $s)
    $toothLight = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(255, 248, 250, 255))
    $toothShade = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(240, 218, 228, 242))
    $numTeeth = 6
    for ($i = 0; $i -lt $numTeeth; $i++) {
        $ty = (24 + $i * 19) * $s
        if ($i % 2 -eq 0) {
            $tp = New-RoundedRectPath ($zipCenterX - $toothW + 2 * $s) $ty $toothW $toothH (3.0 * $s)
            $g.FillPath($toothLight, $tp); $tp.Dispose()
        } else {
            $tp = New-RoundedRectPath ($zipCenterX - 2 * $s) $ty $toothW $toothH (3.0 * $s)
            $g.FillPath($toothShade, $tp); $tp.Dispose()
        }
    }
    $toothLight.Dispose(); $toothShade.Dispose()

    # Golden-amber zipper slider & pull tab
    $sliderW = 34 * $s
    $sliderH = 28 * $s
    $sliderX = $zipCenterX - ($sliderW / 2)
    $sliderY = 136 * $s
    $sliderPath = New-RoundedRectPath $sliderX $sliderY $sliderW $sliderH (7 * $s)
    $sliderBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        [System.Drawing.PointF]::new($sliderX, $sliderY),
        [System.Drawing.PointF]::new($sliderX, $sliderY + $sliderH + 46 * $s),
        [System.Drawing.Color]::FromArgb(255, 252, 211, 77),
        [System.Drawing.Color]::FromArgb(255, 217, 119, 6)
    )
    $g.FillPath($sliderBrush, $sliderPath)
    $sliderPath.Dispose()

    $pullW = 28 * $s
    $pullH = 46 * $s
    $pullX = $zipCenterX - ($pullW / 2)
    $pullY = $sliderY + $sliderH - 4 * $s
    $pullPath = New-RoundedRectPath $pullX $pullY $pullW $pullH (9 * $s)
    $g.FillPath($sliderBrush, $pullPath)
    $pullBorder = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(180, 146, 64, 14), [Math]::Max(1.0, 2.2 * $s))
    $g.DrawPath($pullBorder, $pullPath)
    $pullBorder.Dispose(); $pullPath.Dispose(); $sliderBrush.Dispose()

    # Hole cutout inside pull tab
    if ($size -ge 24) {
        $holePath = New-RoundedRectPath ($zipCenterX - 6 * $s) ($pullY + 21 * $s) (12 * $s) (14 * $s) (4.5 * $s)
        $holeBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(230, $cBot.R, $cBot.G, $cBot.B))
        $g.FillPath($holeBrush, $holePath)
        $holeBrush.Dispose(); $holePath.Dispose()
    }

    # Bottom-right modern format badge pill (rendered at >= 20px for crisp legibility)
    if ($size -ge 20) {
        $isLong = $label.Length -ge 3
        $badgeW = if ($isLong) { 134 * $s } else { 112 * $s }
        $badgeH = 66 * $s
        $badgeX = if ($isLong) { 112 * $s } else { 134 * $s }
        $badgeY = 172 * $s
        $badgeR = 18 * $s

        # Badge shadow
        $bShadow = New-RoundedRectPath $badgeX ($badgeY + 4 * $s) $badgeW $badgeH $badgeR
        $bShadowBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(88, 0, 0, 0))
        $g.FillPath($bShadowBrush, $bShadow)
        $bShadowBrush.Dispose(); $bShadow.Dispose()

        $badgePath = New-RoundedRectPath $badgeX $badgeY $badgeW $badgeH $badgeR
        $badgeBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
            [System.Drawing.PointF]::new($badgeX, $badgeY),
            [System.Drawing.PointF]::new($badgeX + $badgeW, $badgeY + $badgeH),
            $badgeTop,
            $badgeBot
        )
        $g.FillPath($badgeBrush, $badgePath)
        $badgePen = New-Object System.Drawing.Pen($badgeBorder, [Math]::Max(1.2, 2.8 * $s))
        $g.DrawPath($badgePen, $badgePath)
        $badgePen.Dispose(); $badgeBrush.Dispose(); $badgePath.Dispose()

        $fontSize = [float]($(if ($isLong) { 36 } else { 42 }) * $s)
        $font = New-Object System.Drawing.Font('Segoe UI', $fontSize, [System.Drawing.FontStyle]::Bold, [System.Drawing.GraphicsUnit]::Pixel)
        $sf = New-Object System.Drawing.StringFormat
        $sf.Alignment = [System.Drawing.StringAlignment]::Center
        $sf.LineAlignment = [System.Drawing.StringAlignment]::Center
        $sf.FormatFlags = [System.Drawing.StringFormatFlags]::NoWrap
        $textRect = [System.Drawing.RectangleF]::new($badgeX - 1 * $s, $badgeY - 1 * $s, $badgeW + 2 * $s, $badgeH + 2 * $s)
        $g.DrawString($label, $font, [System.Drawing.Brushes]::White, $textRect, $sf)
        $sf.Dispose(); $font.Dispose()
    }

    $g.Dispose()
    return $bmp
}

function Write-MultiResIco([string]$outPath, [int[]]$sizes, [hashtable]$theme) {
    $pngBlobs = New-Object System.Collections.Generic.List[byte[]]
    foreach ($sz in $sizes) {
        $bmp = Render-FluentArchiveBitmap `
            -size $sz `
            -label $theme.Label `
            -cTop $theme.Top -cMid $theme.Mid -cBot $theme.Bot `
            -badgeTop $theme.BadgeTop -badgeBot $theme.BadgeBot -badgeBorder $theme.BadgeBorder
        $ms = New-Object System.IO.MemoryStream
        $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
        $pngBlobs.Add($ms.ToArray())
        $ms.Dispose()
        $bmp.Dispose()
    }

    $fs = [System.IO.File]::Create($outPath)
    $bw = New-Object System.IO.BinaryWriter($fs)

    # ICONDIR header
    $bw.Write([uint16]0)            # reserved
    $bw.Write([uint16]1)            # type: 1 = icon
    $bw.Write([uint16]$sizes.Count) # count

    $offset = 6 + (16 * $sizes.Count)
    for ($i = 0; $i -lt $sizes.Count; $i++) {
        $sz = $sizes[$i]
        $blob = $pngBlobs[$i]
        $dimByte = if ($sz -ge 256) { [byte]0 } else { [byte]$sz }

        $bw.Write($dimByte)              # width
        $bw.Write($dimByte)              # height
        $bw.Write([byte]0)               # color count
        $bw.Write([byte]0)               # reserved
        $bw.Write([uint16]1)             # planes
        $bw.Write([uint16]32)            # bit count
        $bw.Write([uint32]$blob.Length)  # bytes in res
        $bw.Write([uint32]$offset)       # image offset
        $offset += $blob.Length
    }

    foreach ($blob in $pngBlobs) {
        $bw.Write($blob)
    }

    $bw.Dispose()
    $fs.Dispose()
}

function C([int]$a, [int]$r, [int]$g, [int]$b) {
    return [System.Drawing.Color]::FromArgb($a, $r, $g, $b)
}

$formats = @(
    @{ Ext = '7z';  Label = '7Z';  Top = (C 255 62 152 255);  Mid = (C 255 27 102 216);  Bot = (C 255 13 62 148);  BadgeTop = (C 255 16 46 108);  BadgeBot = (C 255 9 30 74);    BadgeBorder = (C 210 147 197 253) },
    @{ Ext = 'zip'; Label = 'ZIP'; Top = (C 255 52 211 153);  Mid = (C 255 16 163 116);  Bot = (C 255 6 95 70);    BadgeTop = (C 255 6 78 59);    BadgeBot = (C 255 4 47 46);    BadgeBorder = (C 210 110 231 183) },
    @{ Ext = 'rar'; Label = 'RAR'; Top = (C 255 167 139 250); Mid = (C 255 124 58 237);  Bot = (C 255 76 29 149);  BadgeTop = (C 255 64 24 128);  BadgeBot = (C 255 40 16 84);   BadgeBorder = (C 210 216 180 254) },
    @{ Ext = 'tar'; Label = 'TAR'; Top = (C 255 251 191 36);  Mid = (C 255 217 119 6);   Bot = (C 255 146 64 14);  BadgeTop = (C 255 120 53 15);  BadgeBot = (C 255 69 26 3);    BadgeBorder = (C 210 253 230 138) },
    @{ Ext = 'gz';  Label = 'GZ';  Top = (C 255 34 211 238);  Mid = (C 255 8 145 178);   Bot = (C 255 14 78 106);  BadgeTop = (C 255 12 74 96);   BadgeBot = (C 255 8 47 64);    BadgeBorder = (C 210 165 243 252) },
    @{ Ext = 'xz';  Label = 'XZ';  Top = (C 255 129 140 248); Mid = (C 255 79 70 229);   Bot = (C 255 49 46 129);  BadgeTop = (C 255 42 38 112);  BadgeBot = (C 255 26 24 72);   BadgeBorder = (C 210 199 210 254) },
    @{ Ext = 'bz2'; Label = 'BZ2'; Top = (C 255 251 113 133); Mid = (C 255 225 29 72);   Bot = (C 255 136 19 55);  BadgeTop = (C 255 112 16 48);  BadgeBot = (C 255 68 10 30);   BadgeBorder = (C 210 254 205 211) },
    @{ Ext = 'iso'; Label = 'ISO'; Top = (C 255 148 163 184); Mid = (C 255 71 85 105);   Bot = (C 255 30 41 59);   BadgeTop = (C 255 30 41 59);   BadgeBot = (C 255 15 23 42);   BadgeBorder = (C 210 203 213 225) },
    @{ Ext = '001'; Label = '001'; Top = (C 255 251 146 60);  Mid = (C 255 234 88 12);   Bot = (C 255 154 52 18);  BadgeTop = (C 255 124 45 18);  BadgeBot = (C 255 67 20 7);    BadgeBorder = (C 210 254 215 170) }
)

$icoSizes = @(16, 24, 32, 48, 64, 128, 256)

# 1. Generate main Smart7zLauncher.ico (7Z sapphire theme)
$mainTheme = $formats[0]
$icoPath = Join-Path $LauncherAssetsDir 'Smart7zLauncher.ico'
Write-MultiResIco $icoPath $icoSizes $mainTheme

# 2. Generate per-format ICO files for Windows File Explorer associations
foreach ($fmt in $formats) {
    $outIco = Join-Path $FormatIconsDir "$($fmt.Ext).ico"
    Write-MultiResIco $outIco $icoSizes $fmt
}

# 3. Generate supersampled & exact-pixel Sparse Package PNG assets (crisp at 100%-200% scaling & Search preview)
$packagePngs = @(
    @{ Name = 'StoreLogo.png';                                 Size = 200 },
    @{ Name = 'Square44x44Logo.png';                           Size = 128 },
    @{ Name = 'Square44x44Logo.scale-150.png';                 Size = 192 },
    @{ Name = 'Square44x44Logo.scale-200.png';                 Size = 256 },
    @{ Name = 'Square44x44Logo.targetsize-32_altform-unplated.png';  Size = 32  },
    @{ Name = 'Square44x44Logo.targetsize-48_altform-unplated.png';  Size = 48  },
    @{ Name = 'Square44x44Logo.targetsize-64_altform-unplated.png';  Size = 64  },
    @{ Name = 'Square44x44Logo.targetsize-96_altform-unplated.png';  Size = 96  },
    @{ Name = 'Square44x44Logo.targetsize-256_altform-unplated.png'; Size = 256 },
    @{ Name = 'Square150x150Logo.png';                         Size = 150 },
    @{ Name = 'Square150x150Logo.scale-150.png';               Size = 225 },
    @{ Name = 'Square150x150Logo.scale-200.png';               Size = 300 }
)
foreach ($entry in $packagePngs) {
    $bmp = Render-FluentArchiveBitmap `
        -size $entry.Size `
        -label $mainTheme.Label `
        -cTop $mainTheme.Top -cMid $mainTheme.Mid -cBot $mainTheme.Bot `
        -badgeTop $mainTheme.BadgeTop -badgeBot $mainTheme.BadgeBot -badgeBorder $mainTheme.BadgeBorder
    $outFile = Join-Path $PackageAssetsDir $entry.Name
    $bmp.Save($outFile, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
}

Write-Host "Generated main icon, $($formats.Count) format icons, and $($packagePngs.Count) package PNG assets successfully." -ForegroundColor Green
