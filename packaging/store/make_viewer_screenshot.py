"""Takes the Microsoft Store screenshot of the Shapeword window watching an AI build (Screenshots/viewer.png).

Starts `shapeword --mcp --headless` as Claude Desktop would, opens `shapeword --watch`, makes its window
1920x1080, sends the tool calls of an examples/ script through the MCP session one by one and captures
the window at the end, looking through the scene's camera (C). Windows only; needs Pillow. The window opens on screen for a few seconds.

    python packaging/store/make_viewer_screenshot.py build/release/app/shapeword.exe [example]
"""
import ctypes
import ctypes.wintypes as wt
import json
import subprocess
import sys
import time
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
OUT = Path(__file__).resolve().parent / "Screenshots" / "viewer.png"
WIDTH, HEIGHT = 1920, 1080

user32 = ctypes.WinDLL("user32", use_last_error=True)
gdi32 = ctypes.WinDLL("gdi32")
dwmapi = ctypes.WinDLL("dwmapi")
user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))  # per-monitor v2: real pixels


def find_window(pid, timeout=20):
    found = []
    proc = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)

    def visit(hwnd, _):
        owner = wt.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user32.IsWindowVisible(hwnd):
            found.append(hwnd)
        return True

    end = time.time() + timeout
    while time.time() < end:
        user32.EnumWindows(proc(visit), 0)
        if found:
            return found[0]
        time.sleep(0.2)
    raise RuntimeError("the watch window did not open")


def frame(hwnd):
    """The window's visible rectangle (without the invisible resize borders) and its full one."""
    visible, full = wt.RECT(), wt.RECT()
    dwmapi.DwmGetWindowAttribute(hwnd, 9, ctypes.byref(visible), ctypes.sizeof(visible))  # EXTENDED_FRAME_BOUNDS
    user32.GetWindowRect(hwnd, ctypes.byref(full))
    return visible, full


def size_window(hwnd):
    """Makes the visible window WIDTH x HEIGHT: the invisible borders are only known once it is shown."""
    user32.ShowWindow(hwnd, 9)  # SW_RESTORE
    for _ in range(10):
        visible, full = frame(hwnd)
        w, h = visible.right - visible.left, visible.bottom - visible.top
        if (w, h) == (WIDTH, HEIGHT):
            return
        user32.SetWindowPos(hwnd, 0, 40, 40, (full.right - full.left) + WIDTH - w,
                            (full.bottom - full.top) + HEIGHT - h, 0x0004)  # SWP_NOZORDER
        time.sleep(0.3)
    raise RuntimeError(f"could not make the window {WIDTH}x{HEIGHT} (it is {w}x{h})")


def press(hwnd, key, scancode):
    """A key press as the window gets it from the keyboard (GLFW reads the scan code)."""
    user32.PostMessageW(hwnd, 0x0100, key, 1 | scancode << 16)  # WM_KEYDOWN
    time.sleep(0.1)
    user32.PostMessageW(hwnd, 0x0101, key, 1 | scancode << 16 | 0xC0000000)  # WM_KEYUP


def capture(hwnd):
    visible, full = frame(hwnd)
    w, h = full.right - full.left, full.bottom - full.top
    screen = user32.GetDC(0)
    dc = gdi32.CreateCompatibleDC(screen)
    bitmap = gdi32.CreateCompatibleBitmap(screen, w, h)
    gdi32.SelectObject(dc, bitmap)
    if not user32.PrintWindow(hwnd, dc, 2):  # PW_RENDERFULLCONTENT: also what OpenGL draws
        raise RuntimeError("PrintWindow failed")

    class BITMAPINFOHEADER(ctypes.Structure):
        _fields_ = [("biSize", wt.DWORD), ("biWidth", wt.LONG), ("biHeight", wt.LONG), ("biPlanes", wt.WORD),
                    ("biBitCount", wt.WORD), ("biCompression", wt.DWORD), ("biSizeImage", wt.DWORD),
                    ("biXPelsPerMeter", wt.LONG), ("biYPelsPerMeter", wt.LONG), ("biClrUsed", wt.DWORD),
                    ("biClrImportant", wt.DWORD)]

    header = BITMAPINFOHEADER(ctypes.sizeof(BITMAPINFOHEADER), w, -h, 1, 32, 0, 0, 0, 0, 0, 0)
    pixels = ctypes.create_string_buffer(w * h * 4)
    gdi32.GetDIBits(dc, bitmap, 0, h, pixels, ctypes.byref(header), 0)
    gdi32.DeleteObject(bitmap)
    gdi32.DeleteDC(dc)
    user32.ReleaseDC(0, screen)
    image = Image.frombuffer("RGBA", (w, h), pixels, "raw", "BGRA", 0, 1).convert("RGB")
    left, top = visible.left - full.left, visible.top - full.top
    return image.crop((left, top, left + WIDTH, top + HEIGHT))


def main():
    exe = str(Path(sys.argv[1] if len(sys.argv) > 1 else ROOT / "build" / "release" / "app" / "shapeword.exe").resolve())
    example = sys.argv[2] if len(sys.argv) > 2 else "pile"
    steps = [s for s in json.loads((ROOT / "examples" / f"{example}.json").read_text(encoding="utf-8"))["steps"]
             if s["tool"] not in ("render_image", "capture_view", "export_gltf", "save_scene")]

    server = subprocess.Popen([exe, "--mcp", "--headless"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL, text=True, encoding="utf-8")
    ids = iter(range(1, 1_000_000))

    def call(method, params):
        server.stdin.write(json.dumps({"jsonrpc": "2.0", "id": next(ids), "method": method, "params": params}) + "\n")
        server.stdin.flush()
        reply = json.loads(server.stdout.readline())
        if "error" in reply or reply.get("result", {}).get("isError"):
            raise RuntimeError(f"{method}: {reply}")
        return reply

    watch = None
    try:
        call("initialize", {"protocolVersion": "2025-06-18", "capabilities": {},
                            "clientInfo": {"name": "claude-ai", "version": "1"}})
        server.stdin.write(json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}) + "\n")
        server.stdin.flush()
        call("tools/call", {"name": steps[0]["tool"], "arguments": steps[0]["arguments"]})
        watch = subprocess.Popen([exe, "--watch"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        hwnd = find_window(watch.pid)
        size_window(hwnd)
        for step in steps[1:]:
            call("tools/call", {"name": step["tool"], "arguments": step["arguments"]})
            time.sleep(0.3)  # as an AI would, more slowly still
        press(hwnd, ord("C"), 0x2E)  # look through the scene's camera, as the user would
        time.sleep(3)
        OUT.parent.mkdir(exist_ok=True)
        capture(hwnd).save(OUT)
        print("wrote", OUT)
    finally:
        if watch:
            watch.terminate()
        server.stdin.close()
        server.wait(timeout=10)


main()
