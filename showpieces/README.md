# Showpieces

The scripts behind the models on [shapeword.app](https://shapeword.app) and in the
[browser demo](https://demo.shapeword.app): a tin robot, a noodle bar, rocky islands in
the sea, a watch movement, a camera, a synthesizer, an orrery and a lunar lander.
An AI wrote them. Each builds one scene description for `apply_scene`, so everything is made of
Shapeword's own shapes: turned profiles, extrusions, tubes, boxes and spheres.

They were modeled after AI-generated concept pictures. The pixel positions in the scripts are places
measured in those pictures, which `Cam` in `kit.py` turns into places in the scene. The synthesizer's camera was solved from the corners of its case, and the orrery's from its rings.

The islands are different: `seascape.py` computes the land (ridges, noise, erosion), the foam along its
shore and the clouds with NumPy and SciPy, and Shapeword imports them, colors the rock and moss by slope
with a node material, and renders. The composition follows Anand Kulkarni's
[procedural landscape](https://blenderartists.org/t/procedural-landscape-with-texturing-learnt-making-this-from-a-tutorial/1339193),
made in Blender; nothing of that picture is used.

The robot monk is not on the site, only here and in the demo. It is inspired by Carlos Sosa's
[Retired Unit](https://blenderartists.org/t/retired-unit/1137988): a robot in a monk's robe, sitting on an old brick
ledge. The design of the robot, the lamp in its hands and the view are our own, and nothing of that picture is used.
The robe is simulated: three cloths fall on the robot's body and come to rest. The worn bricks and the trees are
computed too. For the demo, `monk_demo.py` makes it light: what is far away becomes a panorama, and the bricks and the
cloth keep few faces.

| File | What it is |
|---|---|
| `robot.py`, `noodlebar.py`, `seascape.py`, `watch.py`, `camera.py`, `synth.py`, `orrery.py`, `lander.py` | The models |
| `monk.py`, `monk_robe.py`, `monk_ruin.py`, `monk_trees.py` | The robot monk: the scene, its robe, the bricks and the trees |
| `monk_demo.py` | The light version of the robot monk for the browser demo |
| `kit.py` | Helpers: gears, bands, turned parts, the measuring camera, running Shapeword |
| `demo.py` | Writes the models into the browser demo, and makes the build animation |
| `renders/` | The full renders |

You need Python 3 and [Pillow](https://python-pillow.org) (for the camera, the synthesizer, the orrery and `demo.py`; the synthesizer and the orrery also need numpy), and a release build of
Shapeword, or `SHAPEWORD` set to the path of its executable.

```sh
python robot.py                      # builds the scene: out/robot.shapeword, and a quick view
python robot.py 1600 1195 256 420    # and renders it: width, height, samples, seconds at most
python lander.py 1600 900 256 420    # wide, as on the website
python seascape.py 1600 900 64 240   # needs numpy and scipy; run it before demo.py seascape
python monk.py gpu 1600 900 160 590  # needs numpy, scipy and Shapeword 1.33; gpu renders on the graphics card; run it before demo.py monk
```
