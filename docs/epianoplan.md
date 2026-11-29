# Electric Piano Realism Research & Enhancement Plan (`HotelBar` / `EpPianoProcessor`)

> **Purpose:** Research summary of acoustic physics, DSP techniques, and open-source GitHub reference implementations for realistic **Fender Rhodes** and **Wurlitzer 200A** synthesis, tailored for Fanfare's built-in 4th instrument (`Source/Synth/EP/EpPianoProcessor.h`, *"HotelBar"*).

---

## 1. Executive Summary — Highest-Impact Realism Leaps

A quick look at the initial `EpPianoProcessor.h` architecture shows a clean, real-time-safe modal foundation. To jump from *"good synthetic E-piano"* to *"uncannily real Rhodes & Wurli under the fingers,"* five physical mechanisms matter most:

1. **Fix the Rhodes Beam Boundary Condition (Cantilever vs. Free-Free Bar):**
   - A **free-free bar** (marimba/vibraphone) has modal ratios `{1, 2.756, 5.404, 8.933, ...}`.
   - A **Rhodes tine** is a **clamped-free cantilever beam** (bolted to the tonebar at one end, free at the other, with a sliding tuning spring near the tip). Its bare Euler-Bernoulli ratios are `{1, 6.267, 17.55, 34.39}`, lowered slightly by the tuning spring mass (typically placing the signature "bell" 2nd mode around **5.6×–6.8×** depending on register). Switching from free-free ratios to cantilever ratios immediately replaces the "vibe/marimba" overtone flavor with the true Rhodes bell.
2. **Generate "Bark" Through the Pickup Nonlinearity, Not Just Additive Clang/Noise:**
   - On a real Rhodes, the tine itself vibrates almost sinusoidally at the fundamental after the initial ~30 ms bell transient. The iconic **bark** comes from the **nonlinear magnetic dipole pickup** as the vibrating tine sweeps asymmetrically past the pole piece ($V \propto \frac{d\Phi(x)}{dt}$).
   - On a real Wurlitzer 200A, bark comes from the **nonlinear electrostatic comb pickup** (capacitance vs. reed overlap $C(x)$) feeding the **two-stage NPN preamp**.
   - Running the summed modal **displacement** $x(t)$ through a static asymmetric pickup transfer function (with 2× oversampling or ADAA to prevent aliasing) *automatically* produces velocity-dependent even & odd harmonics, smooth timbre evolution from *pp* to *ff*, and authentic intermodulation between the fundamental and bell partial.
3. **Differentiate Rhodes & Wurli Modulation Topologies:**
   - **Rhodes Suitcase (Peterson Preamp):** True **stereo auto-pan vibrato** (L/R 180° out of phase) driven by incandescent lamp/LDR (vactrol) optical cells with asymmetric sluggish slew.
   - **Wurlitzer 200A:** **Mono amplitude tremolo** driven by a Twin-T oscillator + LDR cell (~5.5–6.5 Hz sweet spot) with a warm, rounded waveform—never stereo panning by default.
4. **Model the Mechanical Envelope of the Instrument (Not Just the Tone):**
   - Key-off **damper felt thunk** (scaled by release velocity / remaining tine amplitude), **re-strike damping** (striking an already-ringing tine partially absorbs its energy before re-exciting it), **sustain pedal harp lift/drop swish**, and subtle **sympathetic tine bleed** when the pedal is down.
5. **Authentic Preamp / Speaker Voicing:**
   - A Rhodes DI sounds radically different from a Rhodes through a **Suitcase Peterson preamp + Baxandall EQ** or a **Fender Twin Reverb** cabinet.
   - A Wurlitzer 200A's signature midrange honk comes heavily from its **built-in dual 4"×8" speakers** and direct-coupled transistor preamp clipping.

---

## 2. Open-Source GitHub Reference Projects & Academic Literature

> **Licensing Note:** Several of the best repos below are **GPL-3.0**. Use them for *studying physics, equations, and DSP architecture*—implement Fanfare's DSP cleanly from first-principles math and published academic papers to avoid license conflicts.

### Top GitHub Repositories to Study

| Repository | Stack / License | Target | Why It's Valuable |
| :--- | :--- | :--- | :--- |
| **[`hal0zer0/openwurli`](https://github.com/hal0zer0/openwurli)** | C++ / Rust / CLAP / VST3 (GPL-3.0) | **Wurlitzer 200A** | The current open-source gold standard for first-principles E-piano modeling (no samples, no IRs). Models a 7-mode Euler-Bernoulli reed, felt-contact hammer dwell filter, field-solved **electrostatic capacitance-vs-overlap pickup**, hand-derived **9-node Modified Nodal Analysis (MNA)** solver for the 200A two-stage NPN preamp, Twin-T LDR tremolo, and Hammerstein polynomial speaker cabinet. |
| **[`Michi71/ToneWerk`](https://github.com/Michi71/ToneWerk)** | C++20 / **JUCE** | **Rhodes (Mk I–VIII, Sparkle Top) & Wurlitzer 200A** | Direct architectural match for Fanfare (JUCE, zero audio-thread allocations). Pure physical modeling of hammer, tine/reed, and pickup with per-key calibration, continuous velocity timbral response, and an MK8-style effects chain. |
| **[`leonardoMirabal/frodhes`](https://github.com/leonardoMirabal/frodhes)** | C / C++ / CLAP / VST3 / AU | **Fender Rhodes** (+ vibe/marimba) | Designed to run real-time even on tiny embedded hardware (M-VAVE FM-1) as well as desktop plugins—excellent proof that convincing tine + tonebar + pickup physical modeling can be **extremely CPU-light**. Includes Stage, Suitcase, Early Felt, and Bell Dyno voicings. |
| **[`hollance/lost-and-found-piano`](https://github.com/hollance/lost-and-found-piano)** | C++ / **JUCE** | Classic `mdaEPiano` port | Great reference for rock-solid JUCE plugin hygiene: parameter smoothing (anti-zipper), voice stealing, stereo width, and lightweight modulation. |
| **[`odoare/Mechanodd`](https://github.com/odoare/Mechanodd)** | C++ / **JUCE** | Physical-modeling beams/plates | Clean JUCE implementation of modal beam resonators and mechanical excitation. |
| **[`grame-cncm/faust`](https://github.com/grame-cncm/faust)** (`physmodels.lib`) | Faust → C++/JUCE | Modal percussion & waveguides | Reference implementations of clamped-free bars, nonlinear hammer strikes, and modal banks. |
| **[`ChowDSP`](https://github.com/jatinchowdhury18)** (`chowdsp_wdf`, `ChowPhaser`, `ChowCentaur`) | C++ / **JUCE** (BSD/GPL varies) | Analog circuit / WDF modeling | Industry-standard open-source C++ references for **Wave Digital Filters (WDF)**, analog phasers (Small Stone / OTA), tone stacks, and anti-aliased nonlinearities (ADAA). |
| **[`giulioz/rdpiano`](https://github.com/giulioz/rdpiano)** | C++ | Roland SA / Rhodes MK-80 | Useful reference for authentic **80s BBD stereo chorus/ensemble** DSP to pair with electric pianos. |

### Key Academic Papers (First-Principles Equations)
1. **Antoine Falaize et al.** — *Port-Hamiltonian / Energy-Preserving Time-Domain Simulation of the Fender Rhodes* (Ph.D. dissertation & DAFx/JASA papers): Modularizes the Rhodes into hysteretic neoprene hammer ($\mathcal{H}$), damped cantilever tine ($\mathcal{B}$), nonlinear magnetic pickup ($\mathcal{P}$), and analog RC load.
2. **Florian Pfeifle (DAFx-17)** — *Real-Time Physical Model of a Wurlitzer and Rhodes Electric Piano*: Covers both tine/tonebar and reed/pickup mechanics validated against real hardware measurements.
3. **NIME 2011** — *The Electromagnetically Sustained Rhodes Piano*: Details tine/tonebar coupling and pickup behavior under high-amplitude dynamics.

---

## 3. Fender Rhodes Realism Techniques

### 3.1 Cantilever Tine + Tonebar Modal Structure
- **Boundary Condition:** Clamped-free Euler-Bernoulli beam:
  - Theoretical ratios: $1.000,\; 6.267,\; 17.55,\; 34.39$.
  - With the **tuning spring** (concentrated mass near the tip) and **tonebar coupling**, real Rhodes tines shift slightly lower and vary across the keyboard:
    - Mode 1: `1.000` (fundamental, long sustain, coupled to the heavy aluminum tonebar)
    - Mode 2: `~5.8 – 6.6` (the iconic "bell/tine" overtone; decays ~4–8× faster than Mode 1)
    - Mode 3: `~15.5 – 17.5` (metallic ping on attack; decays very fast, ~15–40 ms)
    - Mode 4: `~30.0 – 34.0` (only audible on lower notes / hard hits, clamp above Nyquist!)
- **Register-Dependent Decay & Tonebar Coupling:**
  - Because the heavy tonebar acts as an energy reservoir (*asymmetrical tuning fork*), bass notes sustain dramatically longer (8–15 s) than upper treble notes (0.8–2.0 s).
  - Adding a **second slightly detuned fundamental pole** (e.g., $\pm 0.2\text{–}0.8\text{ Hz}$ beat, low amplitude) models the slight coupling/beating between the tine and tonebar resonance—giving sustained chords organic movement instead of a static sine decay.

### 3.2 Nonlinear Magnetic Dipole Pickup (The True Source of Rhodes "Bark")
- **Physics:** The tine tip oscillates vertically by displacement $x(t)$ relative to the pickup pole piece at static offset $z_0$. Magnetic flux follows a dipole-like falloff:
  $$\Phi(x) = \frac{\Phi_0}{1 + \left(\frac{z_0 + x}{d_0}\right)^2} \quad \text{or} \quad \frac{\Phi_0}{\left(1 + \left(\frac{z_0 + x}{d_0}\right)^2\right)^{3/2}}$$
  By Faraday's law, induced voltage is $V(t) \propto \frac{d\Phi}{dt} = \Phi'(x) \cdot \dot{x}(t)$.
- **Why This Matters:**
  - **Symmetry / Voicing Control ($z_0$):** Adjusting the static offset $z_0$ (the exact screw adjustment Rhodes techs do when "voicing" a harp!) continuously morphs the timbre:
    - Centered ($z_0 \approx 0$): Strong **2nd harmonic** (octave-up doubling, hollow/bell-like, classic Suitcase warmth).
    - Offset ($z_0 > 0$): Strong **fundamental + asymmetric even/odd bark** (punchy, growly Mark I Stage).
  - **Automatic Dynamic Bark:** Soft hits stay in the linear region of $\Phi(x)$ → pure, bell-like sine fundamental. Hard hits push $x(t)$ into the steep nonlinear shoulder → rich harmonic growl that naturally cleans up as the tine amplitude decays!
  - **Aliasing Prevention:** Apply **2× oversampling** (per-voice or on the pickup stage) or **First-Order Antiderivative Antialiasing (ADAA)** to the pickup transfer function so high-register bark stays crisp without digital foldover.
- **Pickup Coil Inductance Load:** A real Rhodes harp has 73/88 pickups wired in series-parallel, forming a resonant **RLC lowpass** around **3.5–5.5 kHz** with a gentle presence bump before rolling off. Modeling this with a subtle resonant 2-pole lowpass (e.g., $Q \approx 0.8\text{–}1.2$) sounds far more authentic than a generic 1-pole tone control.

### 3.3 Graduated Neoprene Hammer Tips & Contact Dwell
- Real Rhodes hammers use **graduated durometer neoprene** (soft ~30A in the bass → firm ~90A/wood-core in the treble; pre-1970 Sparkle Tops used felt).
- **DSP Technique:** Model hammer strike brightness as a **contact-time lowpass filter** (a raised-cosine pulse whose width $\tau_c$ shrinks with both MIDI velocity and note pitch).
  - Softer hammers / lower velocity → longer contact time → filters out modes 2 & 3 (warm, mellow).
  - Harder hammers / higher velocity → shorter contact time → strongly excites modes 2 & 3 + short mechanical "thock" impulse.
- **Voicing / Era Parameter:** Exposing a *Hammer Hardness / Era* selector (Felt 60s / Mk I Neoprene / Mk II Hard / Dyno) simply shifts the contact-time curve and pickup proximity!

### 3.4 Bass "Octaving" & Pitch Sag
- When low Rhodes tines are struck hard, large-amplitude deflection shifts the effective stiffness (geometric nonlinearity) and whips the tine slightly off-axis, causing:
  1. A brief **initial pitch sharp/overshoot** (~3–12 cents settling over 30–80 ms), and
  2. Temporary emphasis of the **2nd harmonic** relative to the fundamental.
- Adding a subtle velocity-scaled pitch envelope on bass notes (`MIDI < 55`) dramatically increases perceived weight and realism.

---

## 4. Wurlitzer 200A Realism Techniques

### 4.1 Steel Cantilever Reed + Solder Tip Modal Model
- Like the Rhodes, a Wurlitzer uses a **clamped-free flat steel reed**—not a free-free bar and not a clarinet tube—tuned by filing a **pyramid of solder** on the free tip.
- Because of the flat reed geometry and tip solder mass, the modal ratios sit closer to **~1.0, ~6.3, ~17.6** (with slight per-note variation across the 64-key range A1–C7, as modeled in `openwurli`'s 7-mode Euler-Bernoulli bank).
- **Shorter Sustain & Faster Upper-Mode Decay:** Wurlitzer reeds have no massive tonebar reservoir, so they decay noticeably faster and punchier than a Rhodes, especially in the midrange.

### 4.2 Electrostatic Comb Pickup Nonlinearity (Wurli Bark)
- **Physics:** The grounded steel reed swings inside a toothed aluminum pickup plate charged to ~147 V DC. Capacitance $C(x)$ varies nonlinearly with reed overlap $x(t)$:
  - As the reed swings deep into the comb slot and out the other side, $C(x)$ saturates and folds asymmetrically.
  - Current is $I(t) = V_{\text{bias}} \frac{dC}{dt}$, passed through a high-impedance RC high-pass filter.
- **Perceptual Result:** Unlike the Rhodes' round, bell-like dipole bark, the Wurlitzer's electrostatic pickup produces a **reedy, nasal, edgy midrange growl** (strong 2nd, 3rd, and 5th harmonics with a hollow formant character around **1.5–2.5 kHz**).
- **DSP Implementation:** A lightweight asymmetric waveshaper calibrated to the capacitance-overlap curve (e.g. a smooth rational or tanh + quadratic asymmetry term driven by $x(t)$, differentiated or high-passed) followed by a midrange formant peak (~1.8–2.2 kHz).

### 4.3 Two-Stage Direct-Coupled NPN Preamp & 4"×8" Speaker Cabinet
- **Preamp Saturation:** The 200A's two-stage NPN transistor preamp (`openwurli` models this via 9-node MNA) adds **asymmetric soft-to-hard clipping** when chords are hit hard—crucially, this happens **post-voice-sum** (monophonically across all active voices!), creating authentic **intermodulation** when you slam a bluesy triad or 7th chord.
  - *Key takeaway:* Per-voice pickup nonlinearity gives single-note bark; **post-sum preamp saturation** gives chordal grit and glue!
- **Built-in Dual 4"×8" Speakers:** A huge part of the Wurlitzer's recorded sound (Supertramp, Ray Charles, Donny Hathaway) is its internal speakers:
  - Steep roll-off below ~110–130 Hz (tight, punchy low end, never boomy).
  - Forward presence peak around ~1.2–2.8 kHz.
  - Smooth roll-off above ~5.5–6.5 kHz.
  - Offering a toggleable **Cab / Direct** switch (or speaker blend knob) lets players switch between clean DI and classic miked 200A instantly.

### 4.4 Twin-T Oscillator + Lamp/LDR Mono Tremolo
- Real Wurlitzer tremolo is **monophonic amplitude modulation** (around 5.5–6.5 Hz fixed on hardware, variable in software for flexibility).
- Because it uses an incandescent lamp + CdS photoresistor (LDR) shunting the preamp feedback loop, the modulation curve is **asymmetric** (faster rise, slower exponential release) and slightly **depth-dependent in timbre** (the LDR subtly shifts the preamp's low-frequency response as it modulates).
- **DSP Tip:** Pass a sine/triangle LFO through an asymmetric 1-pole slew filter (`attackCoeff != releaseCoeff`) and modulate gain between `1.0` and `1.0 - depth * 0.85` (never hitting absolute zero).

---

## 5. Global & Mechanical Realism Layer (Both Instruments)

These subtle details separate a "synth patch" from an instrument that feels physically alive:

1. **Mechanical Action Noise Layer (Procedural, Zero Samples Needed):**
   - **Key-Down Thump:** Very short (8–20 ms) bandpass-filtered noise + pitched low thud (~90–160 Hz, slight pitch tracking across the keyboard), scaled by velocity.
   - **Key-Off Damper Thunk:** On note release (or sustain pedal lift), trigger a short, muffled felt-on-metal thump (~15–30 ms, lowpassed ~400–800 Hz) whose level scales with **remaining voice amplitude** (releasing a silent note makes only a tiny mechanical click; releasing a loud ringing note makes a juicy felt choke).
   - **Damper "Bobble" (Optional Vintage Character):** On bass Rhodes notes (`MIDI < 52`), a tiny secondary damped bounce 12–20 ms after key-off mimics heavy bass tines momentarily bouncing off worn damper felts.
   - **Sustain Pedal Noise:** Subtle low-frequency harp-rail thump + brief airy resonance burst when CC64 crosses 64 upward/downward.
2. **Re-Strike & Half-Damped Behavior:**
   - Currently, re-striking the same MIDI note should **reuse the same voice** (a physical tine/reed cannot play two copies of itself!).
   - On re-strike, multiply the existing modal states by a damping factor (e.g., `0.35–0.6` simulating the hammer briefly touching and absorbing energy from the vibrating tine) before adding the new strike impulse. This eliminates unnatural phase cancellation/doubling and feels *incredibly* natural on repeated chords.
3. **Sympathetic Harp Resonance (Lightweight Approximation):**
   - When the sustain pedal is down (all dampers lifted), a real Rhodes harp exhibits subtle sympathetic ringing across octaves and fifths.
   - Cheap DSP trick: Route a small fraction (`-36 dB` to `-28 dB`) of the summed signal through a very short, tuned feedback comb or diffuse modal tank *only while CC64 is down* (or gently excite currently held/undamped voices at harmonic intervals).
4. **Stretch Tuning & Per-Key Micro-Imperfections:**
   - Keep the deterministic per-note hash (already in `EpPianoProcessor.h`!) and expand it to slightly vary:
     - Pitch ($\pm 1.5\text{–}3\text{ cents}$ — controllable via a *Vintage/Condition* knob)
     - Pickup voicing asymmetry ($z_0$) per key (so adjacent notes have slightly different bark thresholds, just like a real hand-voiced harp!)
     - Decay time ($\pm 8\%$)
   - Apply gentle **Railsback stretch tuning** (slightly flat in the extreme bass, slightly sharp in the extreme treble) so octaves lock cleanly with live bands.
5. **Polyphony & Smart Voice Stealing:**
   - `kMaxVoices = 16` can run out fast with sustain pedal jazz/gospel voicings. Bumping to **32–48 voices** (very cheap for 4–6 modal biquads/phasors per voice) with **quietest-or-oldest released-note stealing** and a **5 ms crossfade/fast-damp** prevents audible voice-steal clicks.

---

## 6. Authentic Vintage Signal Chain & Effects

To make *HotelBar* gig-ready right out of the box inside Fanfare:

| Stage | Rhodes Variant | Wurlitzer 200A Variant | DSP Implementation |
| :--- | :--- | :--- | :--- |
| **Preamp / EQ** | **Peterson Suitcase** (active Baxandall Bass/Treble) or **Stage Passive** (Bass Boost / Treble Cut) | **200A 2-Stage NPN** (asymmetric transistor saturation) | Post-sum soft asymmetric clip + 2-band shelving EQ (`Bass` @ 100 Hz, `Treble` @ 3–4 kHz) |
| **Modulation** | **Suitcase Stereo Vibrato** (180° L/R auto-pan with vactrol slew) | **200A Mono Tremolo** (asymmetric LDR amplitude mod) | Shared LFO + asymmetric 1-pole optical smoother; mode selects stereo pan vs. mono AM |
| **Speaker / Cab** | **Fender Twin Reverb** (2×12" open-back, bright sparkle + warm low-mid) or **Suitcase 4×12"** | **Dual 4"×8" Internal Speakers** (tight 120 Hz HPF, 2 kHz honk, 6 kHz LPF) | Lightweight 3–4 biquad cabinet voicing filter (zero-latency, no heavy IR convolution needed) |
| **Optional Classic FX** | **4-Stage OTA Phaser** (Small Stone / Phase 90), **BBD Stereo Chorus** (CE-1), **Spring Reverb** | Subtle **Tape/Tube Drive**, **Spring Reverb** | Can either live in *HotelBar* or leverage Fanfare's existing channel strip FX |

---

## 7. Prioritized Implementation Roadmap for `EpPianoProcessor.h`

### Phase 1 — Quick Wins (Highest Realism-per-Line-of-Code)
1. **Replace Rhodes free-free bar ratios** with **clamped-free cantilever ratios** (`1.0, ~6.15, ~16.8, ~32.5` with subtle register scaling) and register-dependent tonebar sustain.
2. **Add per-voice nonlinear pickup waveshaper** (asymmetric dipole curve for Rhodes with voicing offset $z_0$; electrostatic overlap curve for Wurli) with 2× oversampling or ADAA.
3. **Add post-sum preamp saturation** (subtle asymmetric soft clipping) so hard chords glue and bark together naturally.
4. **Fix Rhodes vs. Wurli modulation:** Stereo vactrol-slewed auto-pan for Rhodes; mono LDR-slewed tremolo for Wurli.
5. **Same-note voice reuse with partial re-strike damping** + bump polyphony from 16 to **32 voices**.

### Phase 2 — Deep Physical & Mechanical Realism
6. **Graduated hammer contact-dwell filter** (velocity + pitch → lowpass excitation spectrum) + *Era/Voicing* parameter (Sparkle Felt / Mk I / Mk II / Dyno / 200A).
7. **Mechanical noise generator:** Key-down thump, velocity/amplitude-scaled key-off damper felt thunk, and CC64 pedal lift/drop swish.
8. **Tonebar coupling detune** (subtle second fundamental pole on Rhodes for slow organic sustain beating) + **bass hard-strike pitch overshoot**.
9. **Lightweight Cabinet/Amp voicing filters** (Twin Reverb / Suitcase / Wurli 4×8" / Direct).

### Phase 3 — Polish & Expressive Extras
10. **Railsback stretch tuning** + per-key pickup asymmetry hash (*Vintage Condition* control).
11. **Subtle sustain-pedal sympathetic harp resonance** (lightweight comb/tank active only when CC64 is down).
12. **Optional built-in 4-stage OTA Phaser & Spring Reverb** presets tailored for classic Rhodes/Wurli gig patches.
