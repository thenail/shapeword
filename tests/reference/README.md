# Reference pictures

Old scenes have to look the same after a change to the renderer. The test section `reference pictures`
(`tests/test_reference_pictures.cpp`) opens each scene here, renders it on the processor (160 x 120, 64 samples, no noise
filter) and compares the picture with the one beside it, by the means of 8 x 8 blocks and of the whole picture. The same
build repeats a picture exactly, grain included. Another compiler gives other grain in `glass`, `volumes` and `room`, so
their blocks may differ more, and the whole picture decides.

| Scene | Holds |
| --- | --- |
| `shapes` | plain shapes, matte to mirror, in sunlight |
| `glass` | clear, tinted and frosted glass, an area light |
| `patterns` | every built-in pattern with relief |
| `nodes` | materials made of nodes |
| `maps` | a picture, normal, roughness and metallic maps, a cut-out |
| `volumes` | ground fog, a spot light's beam, smoke, glowing gas, tinted liquid |
| `room` | the evening look: lamp shades, a mirror, light that bounced, bloom |
| `hair` | grass and fur |

**When it fails**, it names the scene and the worst block, and writes the new picture and the differences (grey: none;
eight times enlarged) to `build/reference-failures`. On GitHub they are an artifact of the run.

**When the change is meant**, run the section with `SHAPEWORD_UPDATE_REFERENCES=1`, look at the new pictures, and say in
the commit why they changed. Leave the `.shapeword` files as they are: that files from earlier versions open and
look as before is part of the test.

**A new feature** of the renderer adds a scene of its own: a script in `make/`, run there with
`shapeword --run <name>.json --out ..`, and its name in `kScenes`.
