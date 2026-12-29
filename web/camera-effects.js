// Colour filters and a replaced background for the camera picture sent to the host.
// shortcut: no ctx.filter, because Safari lacks it; filters are blend modes and blur is a downscale.
export const FILTERS = ['none', 'mono', 'sepia', 'warm', 'cool'];
export const BACKGROUNDS = ['none', 'blur', 'green', 'image'];

const tints = {
  mono: ['saturation', '#808080'],
  sepia: ['color', '#8a6a42'],
  warm: ['soft-light', '#ff9a3c'],
  cool: ['soft-light', '#3c8cff'],
};

export const settings = { filter: 'none', background: 'none', image: null };

let segmenter;
let loading;

function load() {
  loading ??= (async () => {
    const vision = await import('/vendor/mediapipe/vision_bundle.mjs');
    const files = await vision.FilesetResolver.forVisionTasks('/vendor/mediapipe');
    const create = (delegate) => vision.ImageSegmenter.createFromOptions(files, {
      baseOptions: { modelAssetPath: '/vendor/mediapipe/selfie_segmenter.tflite', delegate },
      runningMode: 'VIDEO', outputConfidenceMasks: true, outputCategoryMask: false,
    });
    segmenter = await create('GPU').catch(() => create('CPU'));
  })().catch((error) => { loading = undefined; throw error; });
  return loading;
}

function canvas(width, height) {
  const element = document.createElement('canvas');
  element.width = width;
  element.height = height;
  return element;
}

export function createPainter(onError) {
  let person;
  let small;
  let mask;

  function cutOut(video, width, height) {
    let cut = null;
    segmenter.segmentForVideo(video, performance.now(), (result) => {
      const source = result.confidenceMasks[0];
      if (mask?.width !== source.width || mask.height !== source.height) mask = canvas(source.width, source.height);
      const pixels = new ImageData(source.width, source.height);
      const values = source.getAsFloat32Array();
      for (let i = 0; i < values.length; i++) pixels.data[i * 4 + 3] = values[i] * 255;
      mask.getContext('2d').putImageData(pixels, 0, 0);
      person ??= canvas(width, height);
      const context = person.getContext('2d');
      context.globalCompositeOperation = 'copy';
      context.drawImage(video, 0, 0, width, height);
      context.globalCompositeOperation = 'destination-in';
      context.drawImage(mask, 0, 0, width, height);
      cut = person;
    });
    return cut;
  }

  function background(context, video, x, y, width, height) {
    if (settings.background === 'image' && settings.image) {
      const image = settings.image;
      const scale = Math.max(width / image.width, height / image.height);
      const w = width / scale;
      const h = height / scale;
      context.drawImage(image, (image.width - w) / 2, (image.height - h) / 2, w, h, x, y, width, height);
    } else if (settings.background === 'blur') {
      small ??= canvas(80, 45);
      small.getContext('2d').drawImage(video, 0, 0, small.width, small.height);
      context.drawImage(small, x, y, width, height);
    } else {
      context.fillStyle = '#00b140';
      context.fillRect(x, y, width, height);
    }
  }

  /** Draws one video picture into the rectangle, with the chosen effects. */
  return function paint(context, video, x, y, width, height) {
    const replace = settings.background !== 'none' && (settings.background !== 'image' || settings.image);
    if (replace && !segmenter) {
      load().catch((error) => { settings.background = 'none'; onError(error); });
      // Nothing is sent until the model is there, so the real background never shows.
      context.fillStyle = '#000';
      context.fillRect(x, y, width, height);
      return;
    }
    if (replace) {
      const cut = cutOut(video, Math.round(width), Math.round(height));
      background(context, video, x, y, width, height);
      if (cut) context.drawImage(cut, x, y, width, height);
    } else {
      context.drawImage(video, x, y, width, height);
    }
    const tint = tints[settings.filter];
    if (!tint) return;
    context.save();
    [context.globalCompositeOperation, context.fillStyle] = tint;
    context.fillRect(x, y, width, height);
    context.restore();
    context.fillStyle = '#000';
  };
}
