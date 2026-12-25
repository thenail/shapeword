// Shows a .glb in a canvas with three.js. The scene's own lights are left out: they are in physical
// units meant for the path tracer, so this preview has a fixed studio light instead.

import * as THREE from "three";
import { OrbitControls } from "three/addons/controls/OrbitControls.js";
import { RoomEnvironment } from "three/addons/environments/RoomEnvironment.js";
import { GLTFLoader } from "three/addons/loaders/GLTFLoader.js";

export class SceneView {
    #renderer;
    #scene = new THREE.Scene();
    #camera = new THREE.PerspectiveCamera(40, 1, 0.05, 2000);
    #controls;
    #sun = new THREE.DirectionalLight(0xffffff, 2.2);
    #loader = new GLTFLoader();
    #studio;  // { background, environment }: what surrounds scenes without a sky picture
    #sky = null;
    #light = null;  // a scene's own light for this preview, see setLight
    #lamps = new THREE.Group();
    #model = null;
    #nodes = new Set();  // its objects that are objects of the scene
    #mixer = null;
    #last = 0;
    #parts = [];  // { object, offset } while the model is apart, or on its way there or back
    #apart = 0;  // how far, 0 to 1
    #parting = false;
    #stale = true;  // the picture shows something that has changed since
    #zoomedAt = "";  // where the cursor was at the last zoom
    #zoomPoint = null;  // the surface it was on then
    #pivot = null;  // while the view is being turned: { point } it goes around, and where the camera has it, { seen }
    onParting = () => {};  // told whether the model is apart (or on its way) whenever that changes
    ignoredCameras = new Set();  // names of cameras not to look through when a scene is first shown
    moved = false;  // whether the user has turned the view since it last framed the scene

    constructor(canvas) {
        this.#renderer = new THREE.WebGLRenderer({ canvas, antialias: true });
        this.#renderer.setPixelRatio(Math.min(devicePixelRatio, 2));
        this.#renderer.toneMapping = THREE.NeutralToneMapping;
        this.#renderer.shadowMap.enabled = true;
        this.#renderer.shadowMap.autoUpdate = false;  // only when the scene changes, not when the view does
        this.#scene.background = new THREE.Color(getComputedStyle(canvas.parentElement).backgroundColor);
        const environment = new THREE.PMREMGenerator(this.#renderer);
        this.#scene.environment = environment.fromScene(new RoomEnvironment(), 0.04).texture;
        this.#scene.environmentIntensity = 0.6;
        this.#studio = { background: this.#scene.background, environment: this.#scene.environment };
        environment.dispose();
        this.#sun.castShadow = true;
        this.#sun.shadow.mapSize.set(2048, 2048);
        this.#sun.shadow.normalBias = 0.02;
        this.#scene.add(this.#sun, this.#sun.target, this.#lamps);
        canvas.addEventListener("wheel", (event) => this.#aimZoom(event, canvas), { capture: true, passive: true });
        this.#controls = new OrbitControls(this.#camera, canvas);
        // As in Shapeword's own window: drag pans, right drag or Shift + drag turns, and scrolling goes
        // toward what is under the cursor. On a touch screen one finger still turns and two pan and zoom.
        this.#controls.mouseButtons = { LEFT: THREE.MOUSE.PAN, MIDDLE: THREE.MOUSE.PAN, RIGHT: THREE.MOUSE.ROTATE };
        this.#controls.zoomToCursor = true;
        this.#controls.addEventListener("start", () => (this.moved = true));
        canvas.addEventListener("pointerdown", (event) => {
            this.#zoomedAt = "";
            // A second finger pans and zooms.
            const turns = event.isPrimary && (event.pointerType === "touch" || event.button === 2 || event.shiftKey || event.ctrlKey || event.metaKey);
            this.#pivot = turns ? this.#pivotAt(event, canvas) : null;
        });
        for (const end of ["pointerup", "pointercancel"]) canvas.addEventListener(end, () => (this.#pivot = null));
        this.#camera.position.set(4, 3, 5);
        new ResizeObserver(() => this.#resize(canvas)).observe(canvas.parentElement);
        this.#resize(canvas);
        this.#controls.addEventListener("change", () => {
            this.#stale = true;
            this.#keepPivot();
        });
        canvas.addEventListener("webglcontextrestored", () => this.#sceneChanged());
        // Draws only when something changed or an animation plays, so the graphics card rests otherwise.
        this.#renderer.setAnimationLoop((now) => {
            const seconds = Math.min(0.1, (now - this.#last) / 1000);
            // Parts go back to their places first: the animation counts from there.
            for (const { object, home } of this.#parts) object.position.copy(home);
            if (this.#mixer) {
                this.#mixer.update(seconds);
                this.#sceneChanged();
            }
            if (this.#parts.length) this.#moveParts(seconds);
            this.#last = now;
            this.#controls.update();
            if (!this.#stale) return;
            this.#stale = false;
            this.#renderer.render(this.#scene, this.#camera);
        });
    }

    // Takes the model apart, as in an exploded drawing, or puts it back together.
    takeApart() {
        if (!this.#parts.length && !this.#findParts()) return;
        this.#parting = !this.#parting;
        this.onParting(this.#parting);
    }

    // What to move and where to. Whether there is anything to take apart.
    #findParts() {
        if (!this.#model) return false;
        this.#model.updateWorldMatrix(true, true);
        // An object of the scene is a node of the file; one of several materials has a mesh for each below it.
        const single = [];
        this.#model.traverse((object) => {
            const meshes = object.isMesh ? [object] : object.children.filter((c) => c.isMesh && !this.#nodes.has(c));
            if (!this.#nodes.has(object) || !meshes.length || meshes.some((m) => m.isSkinnedMesh)) return;
            const box = new THREE.Box3();
            for (const mesh of meshes) box.union(new THREE.Box3().copy(mesh.geometry.boundingBox ?? (mesh.geometry.computeBoundingBox(), mesh.geometry.boundingBox)).applyMatrix4(mesh.matrixWorld));
            single.push({ objects: [object], box });
        });
        // What the scene keeps together, such as a pile of logs, moves as one part.
        const parts = [];
        const kept = new Map();
        for (const part of single) {
            const name = part.objects[0].name.replaceAll("_", " ");
            const group = this.#light?.together?.find((starts) => starts.some((start) => name.startsWith(start)));
            const pile = group && kept.get(group);
            if (pile) {
                pile.objects.push(...part.objects);
                pile.box.union(part.box);
                continue;
            }
            if (group) kept.set(group, part);
            parts.push(part);
        }
        for (const part of parts) {
            part.size = part.box.getSize(new THREE.Vector3());
            part.middle = part.box.getCenter(new THREE.Vector3());
        }
        // The ground and what surrounds the scene stay: flat things, and things about as large as all of it.
        const whole = parts.reduce((all, p) => all.union(p.box), new THREE.Box3()).getSize(new THREE.Vector3()).length();
        const moving = parts.filter(({ size }) => size.y > 0.02 * Math.max(size.x, size.z) && size.length() < 0.8 * whole);
        if (moving.length < 2) return false;
        const all = moving.reduce((box, p) => box.union(p.box), new THREE.Box3());
        const center = all.getCenter(new THREE.Vector3());
        const close = 0.02 * all.getSize(new THREE.Vector3()).length();
        // Away from the middle; those around one middle go above the largest of them.
        const stacks = [];
        for (const part of moving.sort((a, b) => b.size.length() - a.size.length())) {
            part.world = part.middle.clone().sub(center);
            const stack = stacks.find((s) => s.middle.distanceTo(part.middle) < close);
            if (!stack) {
                if (stacks.length < 2000) stacks.push({ middle: part.middle, top: part.size.y / 2 });
                continue;
            }
            const lift = stack.top + 0.15 * part.size.y + close + part.size.y / 2;
            part.world.y += lift;
            stack.top = lift + part.size.y / 2;
        }
        // All of it so high that the lowest part is as low as the model was.
        const lowest = Math.min(...moving.map((p) => p.box.min.y + p.world.y));
        for (const part of moving) part.world.y += all.min.y - lowest;
        // In each parent's space, less what a parent that moves itself already carries.
        const by = new Map(moving.flatMap((p) => p.objects.map((object) => [object, p.world])));
        this.#parts = moving.flatMap(({ objects, world }) => objects.map((object) => {
            let up = object.parent;
            while (up && !by.has(up)) up = up.parent;
            const shift = up ? world.clone().sub(by.get(up)) : world.clone();
            const offset = shift.applyMatrix3(new THREE.Matrix3().setFromMatrix4(object.parent.matrixWorld).invert());
            return { object, offset, home: object.position.clone() };
        }));
        this.#apart = 0;
        this.#parting = false;
        return true;
    }

    #moveParts(seconds) {
        const before = this.#apart;
        this.#apart = THREE.MathUtils.clamp(before + (this.#parting ? seconds : -seconds), 0, 1);
        const amount = THREE.MathUtils.smoothstep(this.#apart, 0, 1);
        for (const part of this.#parts) {
            part.home.copy(part.object.position);
            part.object.position.addScaledVector(part.offset, amount);
        }
        if (this.#apart !== before) {
            // The view backs away with them, twice as far in the end, and comes back.
            const back = (1 + amount) / (1 + THREE.MathUtils.smoothstep(before, 0, 1));
            const target = this.#controls.target;
            this.#camera.position.sub(target).multiplyScalar(back).add(target);
            this.#sceneChanged();
        }
        if (!this.#parting && this.#apart === 0) this.#parts = [];
    }

    #sceneChanged() {
        this.#stale = this.#renderer.shadowMap.needsUpdate = true;
    }

    // Before a zoom: puts the point the view turns around at the depth of the surface under the cursor
    // (the view stays the same), so scrolling slows down toward that surface and does not go through it.
    #aimZoom({ clientX, clientY }, canvas) {
        const at = `${clientX},${clientY}`;
        this.#pivot = null;
        if (!this.#model) return;
        this.#camera.updateMatrixWorld();
        if (at !== this.#zoomedAt) {  // else it is still under the cursor
            this.#zoomedAt = at;
            this.#zoomPoint = this.#surfaceAt(clientX, clientY, canvas);
        }
        if (!this.#zoomPoint) return;
        const forward = this.#camera.getWorldDirection(new THREE.Vector3());
        const depth = this.#zoomPoint.clone().sub(this.#camera.position).dot(forward);
        this.#controls.target.copy(this.#camera.position).addScaledVector(forward, Math.max(depth, this.#controls.minDistance));
    }

    #surfaceAt(clientX, clientY, canvas) {
        const { left, top, width, height } = canvas.getBoundingClientRect();
        const cursor = new THREE.Vector2((2 * (clientX - left)) / width - 1, 1 - (2 * (clientY - top)) / height);
        const ray = new THREE.Raycaster();
        ray.setFromCamera(cursor, this.#camera);
        return ray.intersectObject(this.#model, true)[0]?.point ?? null;
    }

    // What to turn around: the middle of the scene when all of it shows, so that it turns in place; else the
    // surface under the cursor. null for the point OrbitControls has.
    #pivotAt({ clientX, clientY }, canvas) {
        if (!this.#model) return null;
        this.#camera.updateMatrixWorld();
        const ball = this.#bounds(true);
        const seen = ball?.center.clone().applyMatrix4(this.#camera.matrixWorldInverse);
        const up = Math.tan(THREE.MathUtils.degToRad(this.#camera.fov / 2));
        const inside = (across, half) => Math.abs(across) + 0.8 * ball.radius < -seen.z * half * 1.25;
        const whole = seen && inside(seen.x, up * this.#camera.aspect) && inside(seen.y, up);
        const point = whole ? ball.center.clone() : this.#surfaceAt(clientX, clientY, canvas);
        return point && { point, seen: point.clone().applyMatrix4(this.#camera.matrixWorldInverse) };
    }

    // OrbitControls turns around the point the camera looks at. Moving both keeps the pivot in its place in the picture.
    #keepPivot() {
        if (!this.#pivot) return;
        this.#camera.updateMatrixWorld();
        const by = this.#pivot.point.clone().sub(this.#pivot.seen.clone().applyMatrix4(this.#camera.matrixWorld));
        this.#camera.position.add(by);
        this.#controls.target.add(by);
    }

    #resize(canvas) {
        const { clientWidth: width, clientHeight: height } = canvas.parentElement;
        if (!width || !height) return;
        this.#renderer.setSize(width, height, false);
        this.#camera.aspect = width / height;
        this.#camera.updateProjectionMatrix();
        this.#stale = true;
    }

    // Surrounds the scene with a panorama, which three.js turns the same way as Shapeword; null for the studio.
    async setSky(url) {
        const sky = url ? await new THREE.TextureLoader().loadAsync(url) : null;
        this.#sky?.dispose();
        this.#sky = sky;
        if (sky) {
            sky.mapping = THREE.EquirectangularReflectionMapping;
            sky.colorSpace = THREE.SRGBColorSpace;
        }
        this.#scene.background = sky ?? this.#studio.background;
        this.#scene.environment = sky ?? this.#studio.environment;
        this.#sceneChanged();
    }

    // Lights the preview as a scene asks: the sun's direction (Z up), color and intensity, how bright the sky
    // is, small lamps { at, color, intensity, distance }, and how low the view may go, in degrees from
    // straight above (so it stays over the ground). `together`: lists of how names start, for parts that
    // stay together when the model is taken apart. null for the usual studio light.
    setLight(light) {
        const { sun = {}, lamps = [], sky = 0.6, lowest = 180 } = light ?? {};
        this.#light = light;
        this.#sun.color.set(sun.color ?? 0xffffff);
        this.#sun.intensity = sun.intensity ?? 2.2;
        this.#scene.environmentIntensity = sky;
        this.#controls.maxPolarAngle = THREE.MathUtils.degToRad(lowest);
        this.#lamps.clear();
        for (const { at: [x, y, z], color, intensity, distance } of lamps) {
            const lamp = new THREE.PointLight(color, intensity, distance);
            lamp.position.set(x, z, -y);
            this.#lamps.add(lamp);
        }
        this.#sceneChanged();
    }

    // `glb`: Uint8Array, or null for an empty scene.
    async show(glb) {
        let gltf = null;
        if (glb) {
            const bytes = glb.buffer.slice(glb.byteOffset, glb.byteOffset + glb.byteLength);
            gltf = await this.#loader.parseAsync(bytes, "");
            const lights = [];
            gltf.scene.traverse((o) => {
                if (o.isLight) lights.push(o);
                if (o.isMesh) o.castShadow = o.receiveShadow = true;
            });
            for (const light of lights) light.removeFromParent();
        }
        const time = this.#mixer?.time ?? 0;
        this.#clear();
        if (!gltf) return;
        this.#model = gltf.scene;
        this.#scene.add(this.#model);
        for (const [object, { nodes }] of gltf.parser.associations) if (nodes !== undefined) this.#nodes.add(object);
        if (gltf.animations.length && !this.still) {
            this.#mixer = new THREE.AnimationMixer(this.#model);
            this.#mixer.clipAction(gltf.animations[0]).play();
            this.#mixer.setTime(time);
        }
        this.#aimSun();
        this.#sceneChanged();
        if (this.moved) return;
        const camera = gltf.cameras.find((c) => !this.ignoredCameras.has(c.name) && !this.ignoredCameras.has(c.parent?.name));
        if (camera) this.#lookThrough(camera);
        else this.frame();
    }

    #lookThrough(camera) {
        camera.updateWorldMatrix(true, false);
        const eye = new THREE.Vector3().setFromMatrixPosition(camera.matrixWorld);
        const forward = camera.getWorldDirection(new THREE.Vector3());
        // Turning the view goes around the point in front of the camera nearest the middle of the scene.
        const ball = this.#bounds(true) ?? new THREE.Sphere(new THREE.Vector3(), 1);
        const distance = Math.max(ball.radius * 0.2, ball.center.clone().sub(eye).dot(forward));
        this.#place(eye, eye.clone().addScaledVector(forward, distance), camera.fov);
    }

    #place(eye, target, fov) {
        const distance = eye.distanceTo(target);
        this.#controls.target.copy(target);
        this.#camera.position.copy(eye);
        this.#camera.fov = fov;
        this.#camera.near = distance / 200;
        this.#camera.far = distance * 100;
        this.#camera.updateProjectionMatrix();
        this.#stale = true;
        this.#controls.minDistance = distance / 100;  // no closer than where the view cuts surfaces off
        this.#zoomedAt = "";
    }

    #clear() {
        this.#sceneChanged();
        this.#mixer?.stopAllAction();
        this.#mixer = null;
        this.#parts = [];
        this.#nodes.clear();
        this.onParting(false);
        if (!this.#model) return;
        this.#model.removeFromParent();
        this.#model.traverse((o) => {
            o.geometry?.dispose();
            o.skeleton?.dispose();
            for (const material of [o.material ?? []].flat()) {
                for (const value of Object.values(material)) if (value?.isTexture) value.dispose();
                material.dispose();
            }
        });
        this.#model = null;
        this.#zoomedAt = "";
    }

    // A sphere around the model. `subject`: without floors, flat things that would make the rest small.
    #bounds(subject = false) {
        const box = new THREE.Box3();
        this.#model?.updateWorldMatrix(true, true);
        this.#model?.traverse((o) => {
            if (!o.isMesh) return;
            const one = new THREE.Box3().setFromObject(o);
            const size = one.getSize(new THREE.Vector3());
            if (!subject || size.y > 0.02 * Math.max(size.x, size.z)) box.union(one);
        });
        if (subject && box.isEmpty()) return this.#bounds();
        return box.isEmpty() ? null : box.getBoundingSphere(new THREE.Sphere());
    }

    #aimSun() {
        const ball = this.#bounds();
        if (!ball) return;
        const { center, radius } = ball;
        const [x, y, z] = this.#light?.sun?.direction ?? [0.5, -0.35, 0.8];
        const toSun = new THREE.Vector3(x, z, -y);
        this.#sun.target.position.copy(center);
        this.#sun.position.copy(center).addScaledVector(toSun.normalize(), 2 * radius);
        const shadow = this.#sun.shadow.camera;
        shadow.left = shadow.bottom = -radius;
        shadow.right = shadow.top = radius;
        shadow.near = 0.5 * radius;
        shadow.far = 3.5 * radius;
        shadow.updateProjectionMatrix();
    }

    // Moves the camera, keeping its direction, so the whole scene shows.
    frame() {
        const ball = this.#bounds(true);
        this.moved = false;
        if (!ball) return;
        const fov = 40;
        const up = Math.tan(THREE.MathUtils.degToRad(fov / 2));
        const distance = (ball.radius / Math.sin(Math.atan(up * Math.min(1, this.#camera.aspect)))) * 0.9;
        const direction = this.#camera.position.clone().sub(this.#controls.target).normalize();
        this.#place(ball.center.clone().addScaledVector(direction, distance), ball.center, fov);
    }

    get aspect() {
        return this.#camera.aspect;
    }

    // This viewpoint as arguments for Shapeword's camera commands: Z up, and a lens in millimeters on a
    // sensor 36 mm across the wider side.
    camera() {
        const zUp = ({ x, y, z }) => [x, -z, y].map((v) => Math.round(v * 1e4) / 1e4);
        const half = Math.tan(THREE.MathUtils.degToRad(this.#camera.fov / 2)) * Math.max(1, this.#camera.aspect);
        return { location: zUp(this.#camera.position), look_at: zUp(this.#controls.target), lens: Math.round(1800 / half) / 100 };
    }
}
