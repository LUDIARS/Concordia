import { encodeVoiceWav } from "./wav.js";

const SPEECH_THRESHOLD = 0.018;
const SILENCE_SECONDS = 0.55;
const MIN_SECONDS = 0.18;
const MAX_SECONDS = 30;

interface MicrophonePorts {
  muted(): boolean;
  volume(value: number): void;
  speech(active: boolean): void;
  utterance(wav: string): void;
  ended(): void;
}

export async function openVoiceMicrophone(ports: MicrophonePorts): Promise<() => void> {
  if (!navigator.mediaDevices?.getUserMedia) throw new Error("マイクを使える HTTPS またはローカル接続で開いてください。");
  const context = new AudioContext();
  let stream: MediaStream | undefined;
  let source: MediaStreamAudioSourceNode | undefined;
  let processor: ScriptProcessorNode | undefined;
  let chunks: Float32Array[] = [];
  let samples = 0;
  let voiced = 0;
  let silent = 0;
  const reset = () => {
    chunks = [];
    samples = voiced = silent = 0;
  };
  const close = () => {
    if (processor) {
      processor.onaudioprocess = null;
      processor.disconnect();
    }
    source?.disconnect();
    stream?.getTracks().forEach(track => track.stop());
    reset();
    void context.close().catch(() => undefined); // Context may already be closing.
  };
  try {
    // Resume while the initial button activation is still available.
    const microphone = navigator.mediaDevices.getUserMedia({
      audio: { channelCount: 1, echoCancellation: true, noiseSuppression: true, autoGainControl: false },
    }).then(result => { stream = result; return result; });
    const [input] = await Promise.all([microphone, context.resume()]).catch(async error => {
      // getUserMedia cannot be aborted. Close tracks if permission is granted after a resume failure.
      void microphone.then(result => result.getTracks().forEach(track => track.stop()), () => undefined);
      throw error;
    });
    input.getAudioTracks().forEach(track => track.addEventListener("ended", ports.ended, { once: true }));
    source = context.createMediaStreamSource(input);
    processor = context.createScriptProcessor(2048, 1, 1);
    const rate = context.sampleRate;
    processor.onaudioprocess = event => {
      const frame = event.inputBuffer.getChannelData(0);
      let energy = 0;
      for (const sample of frame) energy += sample * sample;
      const rms = Math.sqrt(energy / frame.length);
      ports.volume(Math.min(1, rms * 8));
      if (ports.muted()) {
        if (chunks.length) ports.speech(false);
        reset();
        return;
      }
      const talking = rms >= SPEECH_THRESHOLD;
      if (!chunks.length && !talking) return;
      if (!chunks.length) ports.speech(true);
      chunks.push(frame.slice());
      samples += frame.length;
      voiced += talking ? frame.length : 0;
      silent = talking ? 0 : silent + frame.length;
      if (silent < rate * SILENCE_SECONDS && samples < rate * MAX_SECONDS) return;
      const audio = voiced >= rate * MIN_SECONDS ? encodeVoiceWav(chunks, rate) : null;
      reset();
      ports.speech(false);
      if (audio) ports.utterance(audio);
    };
    source.connect(processor);
    // ScriptProcessor needs a connected sink; its output stays silent.
    processor.connect(context.destination);
    return close;
  } catch (error) {
    close();
    throw error;
  }
}
