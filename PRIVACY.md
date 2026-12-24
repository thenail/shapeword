# Privacy

Shapeword collects no personal information, and sends nothing anywhere.

- It has no account, no telemetry, no analytics, no crash reporting and no ads, and it does not
  check for updates. It makes no network connections of its own.
- It reads and writes only the files you or your AI app name (scenes, models, images, renders and
  videos), on your PC. One exception: a render you queue for later keeps a copy of its scene in a folder of
  Shapeword's own (`%LOCALAPPDATA%\Shapeword\renders`) until it is done. The list of the last renders, with a small
  picture of each, stays there.
- To start queued renders when nobody uses the computer, it asks the system how long ago keyboard or mouse were
  last touched. It never sees what was typed or clicked, and only looks while a render is queued.
- The window that shows what the AI builds gets the scene over a local named pipe that only your own
  Windows account can open.
- `shapeword --setup`, and nothing else, changes another program's settings: it adds Shapeword to
  Claude Desktop's settings file and runs `claude mcp add` for Claude Code, and `--setup --remove`
  takes it out again.

What you ask your AI app to build, and what Shapeword answers it, goes to that app; that app's own
privacy policy covers what it does with it.

Questions: https://github.com/thenail/shapeword/issues
