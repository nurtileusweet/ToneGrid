// ToneGrid Studio WebAssembly AudioWorkletProcessor
// Loads compiled tonegrid_wasm.js if present and processes 128-sample blocks through
// the real C++20 SPICE MNA solver (tg_process_block).

class ToneGridSpiceWorklet extends AudioWorkletProcessor {
  constructor() {
    super();
    this.wasmReady = false;
    this.mod = null;
    this.bufPtr = 0;
    this.port.onmessage = async (ev) => {
      const msg = ev.data || {};
      if (msg.type === 'init_wasm' && msg.wasmBinary && typeof createToneGridModule === 'function') {
        try {
          this.mod = await createToneGridModule({ wasmBinary: msg.wasmBinary });
          this.mod._tg_init(sampleRate);
          this.bufPtr = this.mod._malloc(128 * 4);
          this.wasmReady = true;
          this.port.postMessage({ type: 'wasm_ready', ok: true });
        } catch (err) {
          this.port.postMessage({ type: 'wasm_ready', ok: false, error: String(err) });
        }
      } else if (msg.type === 'load_json' && this.wasmReady) {
        const ok = this.mod.ccall('tg_load_circuit_json', 'number', ['string'], [msg.json]);
        this.port.postMessage({ type: 'circuit_loaded', ok: ok === 1 });
      } else if (msg.type === 'set_pot' && this.wasmReady) {
        this.mod._tg_set_pot(msg.index | 0, +msg.value);
      } else if (msg.type === 'set_battery' && this.wasmReady) {
        this.mod._tg_set_battery(+msg.volts, +msg.sag);
      }
    };
  }

  process(inputs, outputs) {
    const input = inputs[0]?.[0];
    const output = outputs[0]?.[0];
    if (!output) return true;
    const n = output.length;
    if (!input) {
      output.fill(0);
      return true;
    }
    if (this.wasmReady && this.mod && this.bufPtr) {
      const heap = new Float32Array(this.mod.HEAPF32.buffer, this.bufPtr, n);
      heap.set(input);
      this.mod._tg_process_block(this.bufPtr, n);
      output.set(heap);
    } else {
      output.set(input);
    }
    return true;
  }
}

registerProcessor('tonegrid-spice-worklet', ToneGridSpiceWorklet);
