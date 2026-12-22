// The worker behind createShapewordWorker(): runs { id, method, args } and answers { id, value | error }.

import { createShapeword } from "./shapeword.js";

const ready = createShapeword();

self.onmessage = async ({ data: { id, method, args } }) => {
    try {
        const value = (await ready)[method](...args);
        const transfer = value instanceof Uint8Array ? [value.buffer] : (value?.images ?? []).map((image) => image.bytes.buffer);
        self.postMessage({ id, value }, transfer);
    } catch (error) {
        self.postMessage({ id, error: String(error?.message ?? error) });
    }
};
