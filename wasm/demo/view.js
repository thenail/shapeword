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
    #mixer = null;
    #last = 0;
    #stale = true;  // the picture shows something that has changed since
    #zoomedAt = "";  // where the cursor was at the last zoom
    #zoomPoint = null;  // the surface it was on then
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
        canvas.addEventListener("pointerdown", () => (this.#zoomedAt = ""));
        this.#camera.position.set(4, 3, 5);
        new ResizeObserver(() => this.#resize(canvas)).observe(canvas.parentElement);
        this.#resize(canvas);
        this.#controls.addEventListener("change", () => (this.#stale = true));
        canvas.addEventListener("webglcontextrestored", () => this.#sceneChanged());
        // Draws only when something changed or an animation plays, so the graphics card rests otherwise.
        this.#renderer.setAnimationLoop((now) => {
            if (this.#mixer) {
                this.#mixer.update(Math.min(0.1, (now - this.#last) / 1000));
                this.#sceneChanged();
            }
            this.#last = now;
            this.#controls.update();
            if (!this.#stale) return;
            this.#stale = false;
            this.#renderer.render(this.#scene, this.#camera);
        });
    }

    #sceneChanged() {
        this.#stale = this.#renderer.shadowMap.needsUpdate = true;
    }

    // Before a zoom: puts the point the view turns around at the depth of the surface under the cursor
    // (the view stays the same), so scrolling slows down toward that surface and does not go through it.
    #aimZoom({ clientX, clientY }, canvas) {
        const at = `${clientX},${clientY}`;
        if (!this.#model) return;
        this.#camera.updateMatrixWorld();
        if (at !== this.#zoomedAt) {  // else it is still under the cursor
            this.#zoomedAt = at;
            const { left, top, width, height } = canvas.getBoundingClientRect();
            const cursor = new THREE.Vector2((2 * (clientX - left)) / width - 1, 1 - (2 * (clientY - top)) / height);
            const ray = new THREE.Raycaster();
            ray.setFromCamera(cursor, this.#camera);
            this.#zoomPoint = ray.intersectObject(this.#model, true)[0]?.point ?? null;
        }
        if (!this.#zoomPoint) return;
        const forward = this.#camera.getWorldDirection(new THREE.Vector3());
        const depth = this.#zoomPoint.clone().sub(this.#camera.position).dot(forward);
        this.#controls.target.copy(this.#camera.position).addScaledVector(forward, Math.max(depth, this.#controls.minDistance));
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
    // straight above (so it stays over the ground). null for the usual studio light.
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
        if (gltf.animations.length) {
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
