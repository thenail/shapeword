# The plugin for AI clients

`make_plugin.py` puts together a folder that Claude Code, Cowork, VS Code, Codex and Gemini CLI can install: the engine
as WebAssembly, and `server.mjs`, which runs it as a local MCP server in Node. The folder is published as its own
repository, so that its root holds the manifests and the engine's 5 MB per version stay out of this one.

Claude's directory refuses any file of 5 MiB or more. The usual build (`-O3`) is over, so build the renderer with `-O2`, the
rest for size (`SHAPEWORD_SMALL`), and inline less at the link. The plugin's tests run as fast (945 KB to spare on
2026-12-23). The `build` workflow, started by hand, does this too and keeps the result as `shapeword-plugin`:

```
cmake --preset wasm -B build/wasm-plugin -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DCMAKE_C_FLAGS_RELEASE="-O2 -DNDEBUG" -DCMAKE_EXE_LINKER_FLAGS="-Wl,-mllvm,-inline-threshold=25" -DSHAPEWORD_SMALL=ON -DSHAPEWORD_BUILD_TESTS=OFF
cmake --build build/wasm-plugin
python packaging/plugin/make_plugin.py build/wasm-plugin/dist build/plugin
node packaging/plugin/test.mjs build/plugin
claude plugin validate --profile directory --strict build/plugin
```

Try it in Claude Code with `claude --plugin-dir build/plugin`.

To publish a new version, commit what changed in `build/plugin` (a clone of `thenail/shapeword-plugin`), tag it `v<version>` and
push both.

What differs from the desktop program: `capture_view` and the picture `apply_scene` returns are small, quick renders (there
is no viewer), rendering uses one core, there is no .mp4, and files stay inside one folder.

[SUBMISSION.md](SUBMISSION.md) has the steps and answers for each directory.
