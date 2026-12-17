const get = id => document.getElementById(id);
const canvas = get("source");
const ctx = canvas.getContext("2d", {alpha: false, willReadFrequently: true});
const size = bytes => `${(bytes / 1024).toFixed(1)} KiB`;
let file, worker, timer, url, generation = 0;

function reset() {
  generation++;
  clearTimeout(timer);
  worker?.terminate();
  if (url) URL.revokeObjectURL(url);
  get("download").removeAttribute("href");
  get("download").setAttribute("aria-disabled", "true");
  get("result").hidden = get("comparison").hidden = true;
  get("change").hidden = true;
  get("size").textContent = get("time").textContent = "—";
  return generation;
}

function schedule(delay = 0) {
  get("value").value = get("quality").value;
  get("quality").style.setProperty("--quality", `${get("quality").value}%`);
  if (!file) return;
  const job = reset();
  get("status").textContent = "Encoding…";
  timer = setTimeout(() => {
    function fail(message) {
      if (generation !== job) return;
      reset();
      get("status").textContent = message;
    }
    try {
      worker = new Worker("worker.js");
      worker.onerror = event => fail(event.message || "Cannot start encoder worker.");
      worker.onmessage = async ({data}) => {
        if (job !== generation) return;
        worker.terminate();
        if (data.error) return fail(data.error);
        url = URL.createObjectURL(data.blob);
        get("result").src = url;
        try {
          await get("result").decode();
        } catch {
          return fail("The browser could not display this WebP.");
        }
        if (job !== generation) return;
        get("result").hidden = get("comparison").hidden = false;
        get("size").textContent = size(data.blob.size);
        get("time").textContent = `${Math.round(data.elapsed)} ms`;
        const change = (data.blob.size / file.size - 1) * 100;
        const badge = get("change");
        badge.textContent = `${change > 0 ? "+" : ""}${change.toFixed(1)}%`;
        badge.classList.toggle("larger", change > 0);
        badge.hidden = false;
        get("status").textContent = "Drag the divider to compare";
        get("download").href = url;
        get("download").download = file.name.replace(/\.[^.]+$/, "") + "-encoded.webp";
        get("download").removeAttribute("aria-disabled");
      };
      const {width, height} = canvas;
      const pixels = ctx.getImageData(0, 0, width, height).data;
      worker.postMessage({pixels, width, height, quality: +get("quality").value,
        preset: +get("preset").value, filter: +get("filter").value}, [pixels.buffer]);
    } catch (error) {
      fail(error.message);
    }
  }, delay);
}

async function load(next) {
  const job = reset();
  file = null;
  get("status").textContent = "Opening image…";
  get("name").textContent = get("dimensions").textContent = "";
  get("original").textContent = "—";
  get("zoom").disabled = true;
  get("zoom").querySelector("span").textContent = "Actual size";
  get("stage").style.width = "";
  ctx.clearRect(0, 0, canvas.width, canvas.height);
  let image;
  try {
    if (!next) {
      const response = await fetch("galaxies.png");
      if (!response.ok) throw new Error("Sample unavailable. Open your own image.");
      next = new File([await response.blob()], "galaxies.png", {type: "image/png"});
    }
    if (!["image/jpeg", "image/png", "image/webp"].includes(next.type))
      throw new Error("Choose a PNG, JPEG or WebP image.");
    image = await createImageBitmap(next);
    if (job !== generation) return;
    const {width, height} = image;
    if (width * height > 12000000 || Math.max(width, height) > 16383)
      throw new Error("Image too large. Resize to 12 MP or less and at most 16,383 px per side.");
    canvas.width = width;
    canvas.height = height;
    get("stage").style.setProperty("--fit", `${65 * width / height}vh`);
    ctx.fillStyle = "white";
    ctx.fillRect(0, 0, width, height);
    ctx.drawImage(image, 0, 0);
    get("name").textContent = next.name;
    get("dimensions").textContent = `${width} × ${height}`;
    get("original").textContent = size(next.size);
    get("zoom").disabled = false;
    file = next;
    schedule();
  } catch (error) {
    if (job === generation) get("status").textContent = error.message;
  } finally {
    image?.close();
  }
}

get("open").onclick = () => get("file").click();
get("file").onchange = event => {
  const selected = event.target.files[0];
  if (selected) load(selected);
  event.target.value = "";
};
document.ondragover = event => event.preventDefault();
document.ondrop = event => {
  event.preventDefault();
  if (event.dataTransfer.files.length) load(event.dataTransfer.files[0]);
};
get("split").oninput = event => {
  const split = event.target.valueAsNumber;
  get("stage").style.setProperty("--split", `${split}%`);
  const labels = get("comparison").querySelectorAll("span");
  labels[0].hidden = split < 20;
  labels[1].hidden = split > 80;
};
get("zoom").onclick = () => {
  const actual = !get("stage").style.width;
  get("stage").style.width = actual ? `${canvas.width}px` : "";
  get("zoom").querySelector("span").textContent = actual ? "Fit image" : "Actual size";
};
get("reset").onclick = () => {
  get("quality").value = get("quality").defaultValue;
  get("preset").selectedIndex = get("filter").selectedIndex = 0;
  schedule();
};
for (const id of ["quality", "preset", "filter"]) get(id).oninput = () => schedule(180);
load();
