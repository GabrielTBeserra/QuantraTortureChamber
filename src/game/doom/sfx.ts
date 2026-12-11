// All audio synthesized with WebAudio — zero asset files.
// Gunshot = filtered noise burst; growls = detuned saws with LFO;
// music = a driving bass/arp loop on an interval timer.

export class Sfx {
  private ctx: AudioContext | null = null;
  private master: GainNode | null = null;
  private musicTimer: ReturnType<typeof setInterval> | null = null;
  private step = 0;

  ensure() {
    if (!this.ctx) {
      this.ctx = new AudioContext();
      this.master = this.ctx.createGain();
      this.master.gain.value = 0.5;
      this.master.connect(this.ctx.destination);
    }
    if (this.ctx.state === 'suspended') void this.ctx.resume();
    return this.ctx;
  }

  private noise(dur: number) {
    const ctx = this.ensure();
    const buf = ctx.createBuffer(1, ctx.sampleRate * dur, ctx.sampleRate);
    const d = buf.getChannelData(0);
    for (let i = 0; i < d.length; i++) d[i] = Math.random() * 2 - 1;
    const src = ctx.createBufferSource();
    src.buffer = buf;
    return src;
  }

  shot() {
    const ctx = this.ensure();
    if (!this.master) return;
    const n = this.noise(0.18);
    const lp = ctx.createBiquadFilter();
    lp.type = 'lowpass'; lp.frequency.setValueAtTime(3200, ctx.currentTime);
    lp.frequency.exponentialRampToValueAtTime(300, ctx.currentTime + 0.15);
    const g = ctx.createGain();
    g.gain.setValueAtTime(0.9, ctx.currentTime);
    g.gain.exponentialRampToValueAtTime(0.001, ctx.currentTime + 0.18);
    // low thump under the crack
    const o = ctx.createOscillator();
    o.type = 'square'; o.frequency.setValueAtTime(110, ctx.currentTime);
    o.frequency.exponentialRampToValueAtTime(40, ctx.currentTime + 0.1);
    const og = ctx.createGain();
    og.gain.setValueAtTime(0.5, ctx.currentTime);
    og.gain.exponentialRampToValueAtTime(0.001, ctx.currentTime + 0.12);
    n.connect(lp).connect(g).connect(this.master);
    o.connect(og).connect(this.master);
    n.start(); o.start(); o.stop(ctx.currentTime + 0.15);
  }

  hit() {
    const ctx = this.ensure(); if (!this.master) return;
    const o = ctx.createOscillator();
    o.type = 'square'; o.frequency.setValueAtTime(300, ctx.currentTime);
    o.frequency.exponentialRampToValueAtTime(140, ctx.currentTime + 0.08);
    const g = ctx.createGain();
    g.gain.setValueAtTime(0.4, ctx.currentTime);
    g.gain.exponentialRampToValueAtTime(0.001, ctx.currentTime + 0.1);
    o.connect(g).connect(this.master); o.start(); o.stop(ctx.currentTime + 0.1);
  }

  demonDie() {
    const ctx = this.ensure(); if (!this.master) return;
    for (const det of [0, 7]) {
      const o = ctx.createOscillator();
      o.type = 'sawtooth';
      o.frequency.setValueAtTime(180 + det * 12, ctx.currentTime);
      o.frequency.exponentialRampToValueAtTime(35, ctx.currentTime + 0.5);
      const g = ctx.createGain();
      g.gain.setValueAtTime(0.28, ctx.currentTime);
      g.gain.exponentialRampToValueAtTime(0.001, ctx.currentTime + 0.5);
      o.connect(g).connect(this.master); o.start(); o.stop(ctx.currentTime + 0.5);
    }
    const n = this.noise(0.3);
    const g = ctx.createGain();
    g.gain.setValueAtTime(0.15, ctx.currentTime);
    g.gain.exponentialRampToValueAtTime(0.001, ctx.currentTime + 0.3);
    n.connect(g).connect(this.master); n.start();
  }

  hurt() {
    const ctx = this.ensure(); if (!this.master) return;
    const o = ctx.createOscillator();
    o.type = 'sawtooth'; o.frequency.setValueAtTime(90, ctx.currentTime);
    o.frequency.linearRampToValueAtTime(60, ctx.currentTime + 0.15);
    const g = ctx.createGain();
    g.gain.setValueAtTime(0.5, ctx.currentTime);
    g.gain.exponentialRampToValueAtTime(0.001, ctx.currentTime + 0.2);
    o.connect(g).connect(this.master); o.start(); o.stop(ctx.currentTime + 0.2);
  }

  growl() {
    const ctx = this.ensure(); if (!this.master) return;
    const o = ctx.createOscillator();
    o.type = 'sawtooth';
    o.frequency.setValueAtTime(70 + Math.random() * 30, ctx.currentTime);
    const lfo = ctx.createOscillator();
    lfo.frequency.value = 9;
    const lg = ctx.createGain(); lg.gain.value = 25;
    lfo.connect(lg).connect(o.frequency);
    const g = ctx.createGain();
    g.gain.setValueAtTime(0.0001, ctx.currentTime);
    g.gain.exponentialRampToValueAtTime(0.16, ctx.currentTime + 0.15);
    g.gain.exponentialRampToValueAtTime(0.001, ctx.currentTime + 0.7);
    const lp = ctx.createBiquadFilter(); lp.type = 'lowpass'; lp.frequency.value = 500;
    o.connect(lp).connect(g).connect(this.master);
    o.start(); lfo.start(); o.stop(ctx.currentTime + 0.7); lfo.stop(ctx.currentTime + 0.7);
  }

  pickup() {
    const ctx = this.ensure(); if (!this.master) return;
    for (const [f, d] of [[660, 0], [880, 0.08]] as const) {
      const o = ctx.createOscillator();
      o.type = 'square'; o.frequency.value = f;
      const g = ctx.createGain();
      g.gain.setValueAtTime(0.2, ctx.currentTime + d);
      g.gain.exponentialRampToValueAtTime(0.001, ctx.currentTime + d + 0.12);
      o.connect(g).connect(this.master);
      o.start(ctx.currentTime + d); o.stop(ctx.currentTime + d + 0.12);
    }
  }

  // doom-ish driving loop: bass eighth notes + sparse lead
  startMusic() {
    if (this.musicTimer) return;
    const ctx = this.ensure();
    const bass = [55, 55, 55, 55, 65.4, 55, 55, 49]; // A A A A C A A G
    this.musicTimer = setInterval(() => {
      if (!this.master) return;
      const beat = this.step++;
      const f = bass[beat % bass.length];
      const o = ctx.createOscillator();
      o.type = 'sawtooth'; o.frequency.value = f;
      const lp = ctx.createBiquadFilter(); lp.type = 'lowpass';
      lp.frequency.value = beat % 4 === 0 ? 900 : 300;
      const g = ctx.createGain();
      const t = ctx.currentTime;
      g.gain.setValueAtTime(0.22, t);
      g.gain.exponentialRampToValueAtTime(0.001, t + 0.19);
      o.connect(lp).connect(g).connect(this.master);
      o.start(t); o.stop(t + 0.2);
      // kick on every beat
      const k = ctx.createOscillator();
      k.frequency.setValueAtTime(120, t);
      k.frequency.exponentialRampToValueAtTime(45, t + 0.09);
      const kg = ctx.createGain();
      kg.gain.setValueAtTime(0.4, t);
      kg.gain.exponentialRampToValueAtTime(0.001, t + 0.12);
      k.connect(kg).connect(this.master); k.start(t); k.stop(t + 0.12);
    }, 200);
  }

  stopMusic() { if (this.musicTimer) { clearInterval(this.musicTimer); this.musicTimer = null; } }
}
