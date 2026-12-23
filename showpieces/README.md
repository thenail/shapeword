# Showpieces

The scripts behind the models on [shapeword.app](https://shapeword.app) and in the
[browser demo](https://demo.shapeword.app): a tin robot, a noodle bar, a watch movement, a
camera and a lunar lander.
An AI wrote them. Each builds one scene description for `apply_scene`, so everything is made of
Shapeword's own shapes: turned profiles, extrusions, tubes, boxes and spheres.

They were modeled after AI-generated concept pictures. The pixel positions in the scripts are places
measured in those pictures, which `Cam` in `kit.py` turns into places in the scene.

| File | What it is |
|---|---|
| `robot.py`, `noodlebar.py`, `watch.py`, `camera.py`, `lander.py` | The models |
| `kit.py` | Helpers: gears, bands, turned parts, the measuring camera, running Shapeword |
| `demo.py` | Writes the models into the browser demo, and makes the build animation |
| `renders/` | The full renders |

You need Python 3 and [Pillow](https://python-pillow.org) (for the camera and `demo.py`), and a release build of
Shapeword, or `SHAPEWORD` set to the path of its executable.

```sh
python robot.py                      # builds the scene: out/robot.shapeword, and a quick view
python robot.py 1600 1195 256 420    # and renders it: width, height, samples, seconds at most
python lander.py 1600 900 256 420    # wide, as on the website
```
