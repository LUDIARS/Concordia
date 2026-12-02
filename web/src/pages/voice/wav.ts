const SAMPLE_RATE = 16_000;

export function encodeVoiceWav(chunks: readonly Float32Array[], sourceRate: number): string {
  const samples = new Float32Array(chunks.reduce((size, chunk) => size + chunk.length, 0));
  let offset = 0;
  for (const chunk of chunks) {
    samples.set(chunk, offset);
    offset += chunk.length;
  }
  const ratio = sourceRate / SAMPLE_RATE;
  const count = Math.min(SAMPLE_RATE * 30, Math.floor(samples.length / ratio));
  const wav = new ArrayBuffer(44 + count * 2);
  const header = new DataView(wav);
  const bytes = new Uint8Array(wav);
  const ascii = (position: number, s: string) => bytes.set(Array.from(s, c => c.charCodeAt(0)), position);
  ascii(0, "RIFF");
  header.setUint32(4, wav.byteLength - 8, true);
  ascii(8, "WAVEfmt ");
  header.setUint32(16, 16, true);
  header.setUint16(20, 1, true);
  header.setUint16(22, 1, true);
  header.setUint32(24, SAMPLE_RATE, true);
  header.setUint32(28, SAMPLE_RATE * 2, true);
  header.setUint16(32, 2, true);
  header.setUint16(34, 16, true);
  ascii(36, "data");
  header.setUint32(40, count * 2, true);

  for (let i = 0; i < count; i++) {
    const start = Math.floor(i * ratio);
    const end = Math.max(start + 1, Math.floor((i + 1) * ratio));
    let sum = 0;
    for (let j = start; j < end; j++) sum += samples[j] ?? 0;
    const amplitude = Math.max(-1, Math.min(1, sum / (end - start)));
    header.setInt16(44 + i * 2, amplitude * (amplitude < 0 ? 32768 : 32767), true);
  }
  let binary = "";
  for (let i = 0; i < bytes.length; i += 8192) binary += String.fromCharCode(...bytes.subarray(i, i + 8192));
  return btoa(binary);
}
