onmessage = async ({data}) => {
  try {
    const response = await fetch("encoder.wasm");
    if (!response.ok) throw new Error(`Cannot load encoder.wasm (HTTP ${response.status}).`);
    const chunks = [];
    let error = "";
    const {instance} = await WebAssembly.instantiate(await response.arrayBuffer(), {
      env: {
        write_chunk(stderr, ptr, length) {
          const bytes = new Uint8Array(instance.exports.memory.buffer, ptr, length);
          if (stderr) error += new TextDecoder().decode(bytes);
          else chunks.push(bytes.slice());
        }
      }
    });
    const {memory, prepare, encode} = instance.exports;
    const ptr = prepare(data.width, data.height);
    if (!ptr) throw new Error("Cannot allocate input. Try a smaller image.");
    new Uint8Array(memory.buffer, ptr, data.pixels.length).set(data.pixels);
    const start = performance.now();
    const rc = encode(data.quality, data.preset, data.filter);
    const elapsed = performance.now() - start;
    if (rc === -2) throw new Error("Out of memory. Try a smaller image.");
    if (rc || !chunks.length) throw new Error(error || `Encoding failed (${rc}).`);
    postMessage({blob: new Blob(chunks, {type: "image/webp"}), elapsed});
  } catch (error) {
    postMessage({error: error.message});
  }
};
