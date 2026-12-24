<#
.SYNOPSIS
    Generates a modern Windows 11 Fluent multi-resolution Smart7zLauncher icon (.ico)
    and updates Sparse Package PNG assets.
#>
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$RootDir = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$LauncherAssetsDir = Join-Path $RootDir 'src\Launcher\Assets'
$PackageAssetsDir = Join-Path $RootDir 'packaging\Assets'
New-Item -ItemType Directory -Force -Path $LauncherAssetsDir, $PackageAssetsDir | Out-Null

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

function Render-FluentArchiveBitmap([int]$size) {
    $bmp = New-Object System.Drawing.Bitmap($size, $size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::AntiAliasGridFit
    $g.Clear([System.Drawing.Color]::Transparent)

    $s = $size / 256.0

    # Soft drop shadow
    if ($size -ge 24) {
        $shadowPath = New-RoundedRectPath (24 * $s) (30 * $s) (208 * $s) (208 * $s) (46 * $s)
        $shadowBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(46, 10, 28, 64))
        $g.FillPath($shadowBrush, $shadowPath)
        $shadowBrush.Dispose(); $shadowPath.Dispose()
    }

    # Main rounded squircle body with sapphire-to-deep-blue gradient
    $bodyX = 24 * $s
    $bodyY = 20 * $s
    $bodyW = 208 * $s
    $bodyH = 208 * $s
    $bodyR = 46 * $s
    $bodyPath = New-RoundedRectPath $bodyX $bodyY $bodyW $bodyH $bodyR

    $gradBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        [System.Drawing.PointF]::new($bodyX, $bodyY),
        [System.Drawing.PointF]::new($bodyX + $bodyW, $bodyY + $bodyH),
        [System.Drawing.Color]::FromArgb(255, 59, 147, 255),
        [System.Drawing.Color]::FromArgb(255, 14, 67, 160)
    )
    $blend = New-Object System.Drawing.Drawing2D.ColorBlend
    $blend.Colors = @(
        [System.Drawing.Color]::FromArgb(255, 62, 152, 255),
        [System.Drawing.Color]::FromArgb(255, 27, 102, 216),
        [System.Drawing.Color]::FromArgb(255, 13, 62, 148)
    )
    $blend.Positions = @(0.0, 0.52, 1.0)
    $gradBrush.InterpolationColors = $blend
    $g.FillPath($gradBrush, $bodyPath)
    $gradBrush.Dispose()

    # Subtle top glass sheen clipped to body
    $g.SetClip($bodyPath)
    $sheenRect = [System.Drawing.RectangleF]::new($bodyX, $bodyY, $bodyW, $bodyH * 0.46)
    $sheenBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        [System.Drawing.PointF]::new($bodyX, $bodyY),
        [System.Drawing.PointF]::new($bodyX, $bodyY + $bodyH * 0.46),
        [System.Drawing.Color]::FromArgb(62, 255, 255, 255),
        [System.Drawing.Color]::FromArgb(0, 255, 255, 255)
    )
    $g.FillRectangle($sheenBrush, $sheenRect)
    $sheenBrush.Dispose()
    $g.ResetClip()

    # Subtle outer/inner highlight border
    $borderPen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(115, 255, 255, 255), [Math]::Max(1.0, 2.2 * $s))
    $g.DrawPath($borderPen, $bodyPath)
    $borderPen.Dispose()
    $bodyPath.Dispose()

    # Zipper track (centered left-of-badge)
    $zipCenterX = 112 * $s
    $trackW = [Math]::Max(1.5, 6 * $s)
    $trackBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(95, 7, 32, 82))
    $g.FillRectangle($trackBrush, $zipCenterX - ($trackW / 2), 20 * $s, $trackW, 186 * $s)
    $trackBrush.Dispose()

    # Metallic silver zipper teeth
    $toothW = 16 * $s
    $toothH = [Math]::Max(1.2, 8.5 * $s)
    $toothStep = 14.5 * $s
    $toothLight = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(245, 232, 240, 252))
    $toothShade = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(220, 178, 198, 224))
    $numTeeth = if ($size -le 20) { 6 } else { 8 }
    for ($i = 0; $i -lt $numTeeth; $i++) {
        $ty = (28 + $i * 15) * $s
        if ($i % 2 -eq 0) {
            $tp = New-RoundedRectPath ($zipCenterX - $toothW + 2 * $s) $ty $toothW $toothH (2.5 * $s)
            $g.FillPath($toothLight, $tp); $tp.Dispose()
        } else {
            $tp = New-RoundedRectPath ($zipCenterX - 2 * $s) $ty $toothW $toothH (2.5 * $s)
            $g.FillPath($toothShade, $tp); $tp.Dispose()
        }
    }
    $toothLight.Dispose(); $toothShade.Dispose()

    # Golden-amber zipper slider & pull tab
    $sliderW = 30 * $s
    $sliderH = 26 * $s
    $sliderX = $zipCenterX - ($sliderW / 2)
    $sliderY = 140 * $s
    $sliderPath = New-RoundedRectPath $sliderX $sliderY $sliderW $sliderH (6 * $s)
    $sliderBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        [System.Drawing.PointF]::new($sliderX, $sliderY),
        [System.Drawing.PointF]::new($sliderX, $sliderY + $sliderH + 46 * $s),
        [System.Drawing.Color]::FromArgb(255, 252, 211, 77),
        [System.Drawing.Color]::FromArgb(255, 217, 119, 6)
    )
    $g.FillPath($sliderBrush, $sliderPath)
    $sliderPath.Dispose()

    $pullW = 24 * $s
    $pullH = 44 * $s
    $pullX = $zipCenterX - ($pullW / 2)
    $pullY = $sliderY + $sliderH - 4 * $s
    $pullPath = New-RoundedRectPath $pullX $pullY $pullW $pullH (8 * $s)
    $g.FillPath($sliderBrush, $pullPath)
    $pullBorder = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(160, 146, 64, 14), [Math]::Max(1.0, 2.0 * $s))
    $g.DrawPath($pullBorder, $pullPath)
    $pullBorder.Dispose(); $pullPath.Dispose(); $sliderBrush.Dispose()

    # Hole cutout inside pull tab
    if ($size -ge 24) {
        $holePath = New-RoundedRectPath ($zipCenterX - 5 * $s) ($pullY + 21 * $s) (10 * $s) (12 * $s) (4 * $s)
        $holeBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(230, 18, 72, 165))
        $g.FillPath($holeBrush, $holePath)
        $holeBrush.Dispose(); $holePath.Dispose()
    }

    # Bottom-right modern "7Z" badge pill (rendered at >= 20px for crisp legibility)
    if ($size -ge 20) {
        $badgeW = 104 * $s
        $badgeH = 56 * $s
        $badgeX = 138 * $s
        $badgeY = 176 * $s
        $badgeR = 16 * $s

        # Badge shadow
        $bShadow = New-RoundedRectPath ($badgeX) ($badgeY + 4 * $s) $badgeW $badgeH $badgeR
        $bShadowBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(75, 5, 22, 56))
        $g.FillPath($bShadowBrush, $bShadow)
        $bShadowBrush.Dispose(); $bShadow.Dispose()

        $badgePath = New-RoundedRectPath $badgeX $badgeY $badgeW $badgeH $badgeR
        $badgeBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
            [System.Drawing.PointF]::new($badgeX, $badgeY),
            [System.Drawing.PointF]::new($badgeX + $badgeW, $badgeY + $badgeH),
            [System.Drawing.Color]::FromArgb(255, 16, 46, 108),
            [System.Drawing.Color]::FromArgb(255, 9, 30, 74)
        )
        $g.FillPath($badgeBrush, $badgePath)
        $badgePen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(200, 147, 197, 253), [Math]::Max(1.0, 2.5 * $s))
        $g.DrawPath($badgePen, $badgePath)
        $badgePen.Dispose(); $badgeBrush.Dispose(); $badgePath.Dispose()

        $fontSize = [float](36 * $s)
        $font = New-Object System.Drawing.Font('Segoe UI', $fontSize, [System.Drawing.FontStyle]::Bold, [System.Drawing.GraphicsUnit]::Pixel)
        $sf = New-Object System.Drawing.StringFormat
        $sf.Alignment = [System.Drawing.StringAlignment]::Center
        $sf.LineAlignment = [System.Drawing.StringAlignment]::Center
        $textRect = [System.Drawing.RectangleF]::new($badgeX, $badgeY - 1 * $s, $badgeW, $badgeH + 2 * $s)
        $g.DrawString('7Z', $font, [System.Drawing.Brushes]::White, $textRect, $sf)
        $sf.Dispose(); $font.Dispose()
    }

    $g.Dispose()
    return $bmp
}

function Write-MultiResIco([string]$outPath, [int[]]$sizes) {
    $pngBlobs = New-Object System.Collections.Generic.List[byte[]]
    foreach ($sz in $sizes) {
        $bmp = Render-FluentArchiveBitmap $sz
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

# 1. Generate multi-resolution ICO for Smart7zLauncher.exe
$icoPath = Join-Path $LauncherAssetsDir 'Smart7zLauncher.ico'
Write-MultiResIco $icoPath @(16, 24, 32, 48, 64, 128, 256)

# 2. Generate Sparse Package PNG assets
foreach ($entry in @(
    @{ Name = 'StoreLogo.png'; Size = 50 },
    @{ Name = 'Square44x44Logo.png'; Size = 44 },
    @{ Name = 'Square150x150Logo.png'; Size = 150 }
)) {
    $bmp = Render-FluentArchiveBitmap $entry.Size
    $outFile = Join-Path $PackageAssetsDir $entry.Name
    $bmp.Save($outFile, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
}

Write-Host 'Generated icons successfully:' -ForegroundColor Green
Get-Item $icoPath, (Join-Path $PackageAssetsDir '*.png') | Select-Object Name, Length, FullName
