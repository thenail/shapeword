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
    #model = null;
    #mixer = null;
    #last = 0;
    ignoredCameras = new Set();  // names of cameras not to look through when a scene is first shown
    moved = false;  // whether the user has turned the view since it last framed the scene

    constructor(canvas) {
        this.#renderer = new THREE.WebGLRenderer({ canvas, antialias: true });
        this.#renderer.setPixelRatio(Math.min(devicePixelRatio, 2));
        this.#renderer.toneMapping = THREE.NeutralToneMapping;
        this.#renderer.shadowMap.enabled = true;
        this.#scene.background = new THREE.Color(getComputedStyle(canvas.parentElement).backgroundColor);
        const environment = new THREE.PMREMGenerator(this.#renderer);
        this.#scene.environment = environment.fromScene(new RoomEnvironment(), 0.04).texture;
        this.#scene.environmentIntensity = 0.6;
        environment.dispose();
        this.#sun.castShadow = true;
        this.#sun.shadow.mapSize.set(2048, 2048);
        this.#sun.shadow.normalBias = 0.02;
        this.#scene.add(this.#sun, this.#sun.target);
        this.#controls = new OrbitControls(this.#camera, canvas);
        this.#controls.addEventListener("start", () => (this.moved = true));
        this.#camera.position.set(4, 3, 5);
        new ResizeObserver(() => this.#resize(canvas)).observe(canvas.parentElement);
        this.#resize(canvas);
        this.#renderer.setAnimationLoop((now) => {
            this.#mixer?.update(Math.min(0.1, (now - this.#last) / 1000));
            this.#last = now;
            this.#controls.update();
            this.#renderer.render(this.#scene, this.#camera);
        });
    }

    #resize(canvas) {
        const { clientWidth: width, clientHeight: height } = canvas.parentElement;
        if (!width || !height) return;
        this.#renderer.setSize(width, height, false);
        this.#camera.aspect = width / height;
        this.#camera.updateProjectionMatrix();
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
    }

    #clear() {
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
        this.#sun.target.position.copy(center);
        this.#sun.position.copy(center).addScaledVector(new THREE.Vector3(0.5, 0.8, 0.35).normalize(), 2 * radius);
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
