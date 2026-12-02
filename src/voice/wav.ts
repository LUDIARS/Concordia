export const MAX_WAV_BYTES = 2 * 1024 * 1024;
const MAX_PCM_BYTES = 16_000 * 2 * 30;
export const MAX_UTTERANCE_BODY = 4 * Math.ceil(MAX_WAV_BYTES / 3) + 256;

export function decodeVoiceWav(encoded: string): { wav: Buffer } | { status: 400 | 413 } {
  if (encoded.length > 4 * Math.ceil(MAX_WAV_BYTES / 3)) return { status: 413 };
  if (encoded.length % 4 !== 0 || !/^[A-Za-z0-9+/]+={0,2}$/u.test(encoded)) return { status: 400 };
  const wav = Buffer.from(encoded, "base64");
  if (wav.length > MAX_WAV_BYTES) return { status: 413 };
  if (wav.length < 44 || wav.toString("ascii", 0, 4) !== "RIFF" || wav.toString("ascii", 8, 12) !== "WAVE"
    || wav.readUInt32LE(4) !== wav.length - 8) return { status: 400 };

  let format = false;
  let pcm = false;
  let offset = 12;
  while (offset + 8 <= wav.length) {
    const chunk = wav.toString("ascii", offset, offset + 4);
    const size = wav.readUInt32LE(offset + 4);
    const start = offset + 8;
    offset = start + size + size % 2;
    if (offset > wav.length) return { status: 400 };
    if (chunk === "fmt ") {
      if (format || size < 16 || wav.readUInt16LE(start) !== 1 || wav.readUInt16LE(start + 2) !== 1
        || wav.readUInt32LE(start + 4) !== 16_000 || wav.readUInt32LE(start + 8) !== 32_000
        || wav.readUInt16LE(start + 12) !== 2 || wav.readUInt16LE(start + 14) !== 16) return { status: 400 };
      format = true;
    }
    if (chunk === "data") {
      if (size > MAX_PCM_BYTES) return { status: 413 };
      if (pcm || !format || !size || size % 2) return { status: 400 };
      pcm = true;
    }
  }
  return format && pcm && offset === wav.length ? { wav } : { status: 400 };
}
