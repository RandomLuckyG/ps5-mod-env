"""PS5 .jxr/.png/.jpg screenshot conversion (Pillow if present, else Windows WIC)."""

import subprocess
import sys
from pathlib import Path
from typing import Any, Dict, Optional, Tuple

try:
    from PIL import Image  # type: ignore
    HAS_PILLOW = True
except ImportError:
    HAS_PILLOW = False


def convert_screenshot(in_path: Path, out_path: Path, crop: Optional[Tuple[int, int, int, int]] = None,
                       max_dim: int = 1280) -> Dict[str, Any]:
    """
    Convert PS5 .jxr (4K HDR) / .png / .jpg to cropped & downscaled .jpg/.png for AI vision.
    Uses Pillow if installed; otherwise uses Windows WIC (.NET PresentationCore WmpBitmapDecoder)
    which natively decodes .jxr HDR on Windows.
    """
    ext = out_path.suffix.lower()
    if HAS_PILLOW and in_path.suffix.lower() != ".jxr":
        im = Image.open(in_path)
        if crop:
            x, y, w, h = crop
            im = im.crop((x, y, x + w, y + h))
        if max_dim and max(im.size) > max_dim:
            im.thumbnail((max_dim, max_dim))
        if ext in (".jpg", ".jpeg"):
            im = im.convert("RGB")
        im.save(out_path)
        return {"ok": True, "backend": "pillow", "out_path": str(out_path), "size": list(im.size)}

    if sys.platform == "win32":
        cx, cy, cw, ch = crop if crop else (0, 0, 0, 0)
        enc = "JpegBitmapEncoder" if ext in (".jpg", ".jpeg") else "PngBitmapEncoder"
        ps_script = f"""
Add-Type -AssemblyName PresentationCore
$stream = [System.IO.File]::OpenRead('{str(in_path).replace("'", "''")}')
$dec = [System.Windows.Media.Imaging.BitmapDecoder]::Create($stream, 'PreservePixelFormat', 'OnLoad')
$bmp = $dec.Frames[0]
if ({cw} -gt 0 -and {ch} -gt 0) {{
    $bmp = New-Object System.Windows.Media.Imaging.CroppedBitmap($bmp, (New-Object System.Windows.Int32Rect({cx},{cy},{cw},{ch})))
}}
$scale = 1.0
if ({max_dim} -gt 0) {{
    $m = [Math]::Max($bmp.PixelWidth, $bmp.PixelHeight)
    if ($m -gt {max_dim}) {{ $scale = {max_dim} / [double]$m }}
}}
if ($scale -lt 1.0) {{
    $bmp = New-Object System.Windows.Media.Imaging.TransformedBitmap($bmp, (New-Object System.Windows.Media.ScaleTransform($scale, $scale)))
}}
$enc = New-Object System.Windows.Media.Imaging.{enc}
$enc.Frames.Add([System.Windows.Media.Imaging.BitmapFrame]::Create($bmp))
$out = [System.IO.File]::Create('{str(out_path).replace("'", "''")}')
$enc.Save($out)
$out.Close()
$stream.Close()
"""
        proc = subprocess.run(["powershell", "-NoProfile", "-Command", ps_script], capture_output=True, text=True, timeout=20)
        if proc.returncode == 0 and out_path.exists():
            return {"ok": True, "backend": "windows_wic", "out_path": str(out_path)}
        return {"ok": False, "backend": "windows_wic", "error": proc.stderr.strip()}

    return {"ok": False, "backend": "none", "error": "Install Pillow or run on Windows WIC for .jxr decoding"}


_last: Dict[str, Any] = {"small": None}


def changed_percent(path: Path) -> Optional[float]:
    """How many percent of the picture differ from the screenshot before this one (None: first one, or no Pillow).
    About 0 after a press: the press probably did nothing. A moving game always differs."""
    if not HAS_PILLOW:
        return None
    try:
        with Image.open(path) as im:
            small = im.convert("L").resize((64, 36)).tobytes()
    except OSError:
        return None
    before, _last["small"] = _last["small"], small
    if before is None:
        return None
    return round(100.0 * sum(abs(a - b) > 8 for a, b in zip(small, before)) / len(small), 1)
