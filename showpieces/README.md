# Showpieces

The scripts behind the models on [shapeword.app](https://shapeword.app) and in the
[browser demo](https://demo.shapeword.app): a tin robot, a noodle bar, rocky islands in
the sea, a watch movement, a camera, a synthesizer, an orrery, a glass sculpture and a lunar lander.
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

The stove and the car are not on the site either, only here and in the demo. They are our own designs, built from the inside out: not modeled after
any picture, maker or model. Both are design studies: the stove is not tested or approved, and the car's strength, crash
safety and range are not calculated.

**A tiled wood stove.** The smoke climbs through a stone core, falls down two side channels and leaves through the middle,
as in the old Swedish tiled stoves.

| In the room | Cut through, from the side |
|---|---|
| ![A round stove with white tiles, a fire behind curved glass and birch logs below](renders/stove.jpg) | ![The stove cut through from the side, with labels and arrows for air and smoke](renders/stove_side.jpg) |
| **Cut across, from the front** | **Taken apart** |
| ![The stove cut across from the front, with labels and arrows for air and smoke](renders/stove_front.jpg) | ![The parts of the stove lifted apart, numbered in the order they are built](renders/stove_apart.jpg) |

**An electric family car.** Battery, drive unit, crash structure, suspension, cooling and cabin.

| Without its outer body | Cut lengthwise |
|---|---|
| ![The whole car without its outer body, with labels](renders/car.jpg) | ![The car cut lengthwise, with labels](renders/car_side.jpg) |
| **The platform** | **Taken apart** |
| ![The platform with battery cells, motor and wheels, with labels](renders/car_platform.jpg) | ![The car lifted apart in eight numbered layers](renders/car_apart.jpg) |

| File | What it is |
|---|---|
| `robot.py`, `noodlebar.py`, `seascape.py`, `watch.py`, `camera.py`, `synth.py`, `orrery.py`, `glass.py`, `lander.py` | The models |
| `monk.py`, `monk_robe.py`, `monk_ruin.py`, `monk_trees.py` | The robot monk: the scene, its robe, the bricks and the trees |
| `monk_demo.py` | The light version of the robot monk for the browser demo |
| `stove.py`, `stove_views.py`, `fire.py` | The stove: its parts, the views and labels, the flames |
| `car_inside.py`, `car.py`, `car_skin.py` | The car: its inside and the four views, the wheels and helpers, the body shape |
| `own_demo.py` | The light versions of the stove and the car for the browser demo |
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
python stove.py side 1700 1500 256 420    # room, side, front or exploded; needs numpy and scipy
python stove_views.py side           # puts the labels on that render
python car_inside.py side 1920 1150 40 200    # whole, side, platform or apart; needs numpy and scipy; run it with whole before demo.py car
```
