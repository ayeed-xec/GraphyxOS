<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Sound: from a program to the card

This spec covers sound in GRAPHYX: the frameworks CoreAudioTypes, CoreAudio, AudioToolbox and
AudioUnit, the service `coreaudiod`, the driver for Intel High Definition Audio, and the C code they
share. The decisions are ADR-1230 to ADR-1259 in [../DECISIONS.md](../DECISIONS.md). What is
finished, what is next and what is not verified is in [audio-progress.md](audio-progress.md).

Target: macOS 26.5, x86_64 and arm64. Nothing below has run yet. A claim about what macOS does is
`pending-probe` unless its source says it.

## Sources

| Id | Source | Licence, and what we do with it |
|---|---|---|
| A1 | IOAudioFamily-740.1, the release `macos-265` names, commit `6fdf514055a9868fe20e4dc3845b78dfa5e27110`, tree `9ce84504177fdef02fdb58236e6e47e95326ab82` | APSL-2.0 at the root, APSL-1.1 in the files. Used, without `PCMBlitterLib` (see "What Apple publishes") |
| A2 | the same tree, `IOAudioFamily-README.rtf` and the comments of `IOAudioEngine.h`, `IOAudioTypes.h` | as A1 |
| D1 | `developer.apple.com/documentation/coreaudio`, `/coreaudiotypes`, `/audiotoolbox`: names, types, parameters, the text of each function | all rights reserved: read, never copied |
| D2 | Apple Core Audio Format Specification, `developer.apple.com/library/archive/documentation/MusicAudio/Reference/CAFSpec` | all rights reserved, "for reference only": read, never copied |
| H1 | Intel High Definition Audio Specification, revision 1.0a, `intel.com/content/dam/www/public/us/en/documents/product-specifications/high-definition-audio-specification.pdf` | public; may be copied for internal use only: read, no text or table of it in the tree |
| F1 | RFC 9639, Free Lossless Audio Codec | the format is open; we write our own decoder |
| F2 | `github.com/ietf-wg-cellar/flac-test-files` | CC0-1.0: test files |
| F3 | Microsoft RIFF/WAVE and `WAVEFORMATEXTENSIBLE` documentation; EBU Tech 3306 (RF64) and ITU-R BS.2088 (BW64) | read only |
| F4 | Apple's AIFF 1.3 and AIFF-C specifications | read only |
| N1 | `objc2-core-audio` and `objc2-core-audio-types` 0.3.2, `crates.io` | Zlib, Apache-2.0 or MIT: the numbers of constants only (ADR-1257) |

### What Apple publishes, and what not

- Of the 171 projects of `macos-265`, one is about sound: IOAudioFamily. It is the kernel's
  framework for drivers of sound cards: devices, engines, streams, controls, and the time at which
  the ring of samples begins again. It holds no driver.
- Its five files for converting samples, in `PCMBlitterLib`, do not carry the APSL notice but an Apple
  grant in words of its own, which `Tools/ci/licence-policy.txt` does not know. Nothing else in the family refers to them, and our
  kernel converts no samples. They are pruned, and the question does not arise.
- Not published: CoreAudio, AudioToolbox, `coreaudiod`, AppleHDA, and every codec except Apple
  Lossless (`github.com/macosforge/alac`, Apache-2.0). MP3, AAC and Apple Lossless wait for the
  owner's word after the report of phase 2.
- `github.com/apple/AudioUnitSDK` (Apache-2.0) helps to write audio units in C++. We need nothing of
  it: the interface of an audio unit is a C table of functions.
- The sample "Creating an Audio Server Driver Plug-in" and the Core Audio utility classes are not
  used and were not downloaded. Their licences were not read.

## The parts

```
 program                                                         coreaudiod                 kernel
 ┌───────────────────────────────────────────────┐   messages  ┌──────────────────┐
 │ AudioToolbox: queues, converters, files,      │◄───────────►│ control thread   │ properties, clients,
 │   output and mixer units, system sounds       │             │                  │ limits, settings
 │ CoreAudio: devices, properties, callbacks     │             ├──────────────────┤
 │   one real-time thread for each device in use │──ring──────►│ one real-time    │──ring──► HDAudio.kext
 │                                               │◄─clock page─│ thread for each  │◄─times── on IOAudioFamily
 └───────────────────────────────────────────────┘             │ running device   │          │ DMA
        libaudiocore, in all three places of user space        └──────────────────┘          ▼ card, codec
```

| Part | Where | What it is |
|---|---|---|
| `libaudiocore` | `Libraries/libaudiocore` | plain C11, static, hidden names: formats, layouts, conversion, rates, mixing, volume, the clock filter, rings, messages |
| CoreAudioTypes | `Frameworks/CoreAudioTypes` | headers, and a library with almost nothing in it |
| CoreAudio | `Frameworks/CoreAudio` | the public interface to devices, and the program's half of the service |
| `libaudiofile` | `Libraries/libaudiofile` | plain C11, static, hidden names: reads and writes sound files |
| AudioToolbox | `Frameworks/AudioToolbox` | the public interface to queues, converters, files and units |
| AudioUnit | `Frameworks/AudioUnit` | re-exports AudioToolbox, for programs that link the older name |
| `coreaudiod` | `Services/coreaudiod` | the service: `src/core` in plain C without Mach, `src/platform` with it |
| IOAudioFamily | `Kernel/Extensions/IOAudioFamily` | Apple's, pinned |
| HDAudio | `Kernel/Extensions/HDAudio` | ours: `hda.c` without kernel headers, and IOKit classes around it |

Everything that decides something is plain C that takes its time, its memory and its outside world
as arguments. It is built for the host, where it runs under sanitizers, fuzzers and a clock that the
test turns (ADR-1231).

## How sound travels

All times are on the *device's clock*: a count of sample frames since the device was started, and
the host time (`mach_absolute_time`) that belongs to it. The names used below:

| | Meaning | At 48 kHz |
|---|---|---|
| B | frames a program asks for in one callback, `kAudioDevicePropertyBufferFrameSize` | 512 when it says nothing; 32 to 4096 |
| M | the grid on which the service wakes | 32 frames, 0.67 ms |
| S | how long before the card plays a frame the service begins to write it | 48 frames, 1 ms, until measured |
| H | what the card itself adds: its FIFO and the codec's delay | read from the card |

1. **The card** plays a ring of 16,384 frames without end. Eight times a turn it interrupts; the
   driver then reads the position *and* the host time together and writes the pair down. That the
   interrupt came late does not matter, for the pair is true whenever it is read.
2. **The service** turns these pairs into a smooth line with a second-order filter: for each sample
   frame a host time, and the true rate of the card, which is never exactly 48,000. It publishes the
   line on the *clock page*, which programs can only read. A counter that is odd while the page is
   being written tells a reader to read again.
3. **The program's thread** sleeps until `time(k·B) - S - M - B`, and then has the length of B to
   work. It calls each callback with the buffers and three time stamps that CoreAudio documents
   (D1, `AudioDeviceIOProc`), adds the results as 32-bit floats and writes them into its own ring at
   their absolute place, then moves the mark of what is valid.
4. **The service's thread** sleeps until `time(h) - S`, where h is the next place at which the cycle of
   any running program ends, rounded down to the grid M. It adds what every program has for the
   frames up to h, applies volume, converts to the card's format and writes into the card's ring.
   It never writes more than 512 frames ahead in one turn, also when nobody plays; a program that starts
   is told the first frame that is not written yet, and its first cycle begins there or later.
5. **Behind the card**, the driver erases what has been played. When nobody writes, the card plays
   silence, and never the same third of a second again and again.

Nobody waits for anybody. The service does not wake programs and does not ask them for anything; a
program that hangs, crawls or lies delivers no frames for that time, is silent for that time, and
changes nothing for the others. That is not a check added to the design, it is its shape (ADR-1234).

One program with B = 512 costs the service 94 wakes a second; a second one with B = 64 makes it 750;
no set of programs can make it more than 1,500, because of the grid.

### Frames that did not come

The service saw where a program's valid frames end. When they end inside what it mixes, it lets the
program's last sample fade to zero over 64 frames instead of breaking off, counts an overload, and the
program hears `kAudioDeviceProcessorOverload`. When frames come again, they fade in.

### Rates and formats

The card runs at one rate, which the user or a program sets
(`kAudioDevicePropertyNominalSampleRate`). A program at the level of CoreAudio works at that rate in
32-bit float. Output units, queues and files convert in the program, in its own time, so an expensive
conversion is paid by who wants it and cannot delay others. The service converts no rates.

The card is opened with 24 or 32 bits when it can. At 16 bits, TPDF dither is added, except when one
program plays at full volume: then its 16-bit samples reach the card unchanged, bit for bit.

### Delay

From the moment a callback begins to the moment its first frame leaves the card: `B + M + S + H`.
Programs are told the truth about it: M + S is `kAudioDevicePropertySafetyOffset` and H is
`kAudioDevicePropertyLatency`.

| Case, at 48 kHz, without H | Aim |
|---|---|
| a program that sets nothing (B = 512) | 12.3 ms |
| B = 128 | 4.3 ms |
| B = 64, real hardware, for hours without a gap | 3.0 ms |
| B = 32 | works; no promise |
| from `AudioDeviceStart` to the first callback, device at rest | under 50 ms |

S is a number of the driver, not of the service. In QEMU the position of the card moves in jumps as
its host allows, so there S is larger and is found by measurement. Real cards are `Not verified` until
somebody runs one.

### What it may cost

| | Aim, one core of the machine that CI uses |
|---|---|
| mixing one stereo program at 48 kHz | under 0.02 % |
| the service with 32 programs, B = 512 | under 2 % with its wakes |
| 44.1 to 48 kHz stereo, normal quality | over 500 times as fast as sound |
| allocations, locks or messages in a real-time thread | none |

The comparison with Apple's own code is a probe on the owner's Mac (R548, R549), and nothing else
may be called "as fast as Apple's" (as ADR-902).

## The sound core

- **Formats.** `AudioStreamBasicDescription` to one internal description, or a refusal. PCM of 8, 16,
  20, 24 and 32 bits, integer and float, 64-bit float, both byte orders, packed or high- or
  low-aligned, interleaved or not; mu-law and A-law. Every size is computed with checked arithmetic.
- **Scale.** An integer of n bits is divided by 2^(n-1). Back, it is multiplied, rounded to the nearest
  with ties to even, and limited. So 16- and 24-bit samples survive the way through float unchanged,
  and a test tries all of them. A value that is not a number becomes 0; infinity becomes full scale.
- **Layouts.** Layout tags, bitmaps and lists of descriptions; matrices between them with the
  coefficients of ITU-R BS.775. A layout without a rule is refused, not guessed.
- **Rates.** A polyphase FIR with a Kaiser window. When the two rates have a small common ratio, each
  phase is exact; otherwise phases are interpolated. The filters are made when a converter is made.

  | Quality | Pass band, of the lower rate | Stop band | Ripple |
  |---|---|---|---|
  | min, low | 0.40 | 80 dB | 0.1 dB |
  | medium (the default) | 0.45 | 100 dB | 0.01 dB |
  | high | 0.4535 | 120 dB | 0.001 dB |
  | max | 0.4583 | 140 dB | 0.001 dB |

  `Tests/host/audiocore_rate` measures it: sines over the whole pass band, and above the lower rate's
  half, go through the converter, and what comes out is taken apart into the sine and the rest. The
  sums of max are of double precision, because those of floats have a noise of about -140 dB.
- **Mixing and volume.** Floats are added. Volume moves in a straight line over 10 ms, so that no step
  is heard.
- **Vectors.** SSE2 and AVX2, chosen when the program starts, and NEON. Each has the same result as
  the scalar code, to the last bit, for every length and alignment (as ADR-895). Sums of a filter are
  defined as sixteen partial sums without fused operations, so this holds for them as well. Fused ones would
  be 11 to 18 % faster (ADR-1241).

## Files

WAV (with RF64, BW64 and `WAVE_FORMAT_EXTENSIBLE`), AIFF, AIFF-C and CAF are read and written. FLAC is
read in its own container, not in Ogg. MPEG-4 files with sound are read, but not those in fragments; so
are MP3 files and AAC as ADTS. The readers are plain C: they take a function that reads at an offset,
take no memory that the file sizes, check every length against the file, and have limits for chunks
(65,536), channels (1,024; FLAC 8), markers and text (16 MiB in all). The writers leave a file that is
valid after each call of close, and after a crash one whose samples can be found.

Our FLAC decoder is written from F1. The CRCs of its blocks are checked, a frame with a wrong CRC is silence
of its length and is reported, and its tests are F2.

## CoreAudio.framework

Objects have numbers, classes and properties, and everything is a property (D1). The system is object
1. The framework declares all public names first, with our own headers; a function is exported when it
works (as ADR-900).

| In phase 3 | Later, and refused with `kAudioHardwareUnsupportedOperationError` or an absent property until then |
|---|---|
| system, device, stream and control objects | aggregate devices, process taps |
| properties, listeners with functions and blocks | plug-ins for the service (`AudioServerPlugIn`), AudioDriverKit |
| callbacks by function and by block, start, stop, start at a time | encoded output (AC-3) |
| device time, nearest start, translation of times | MIDI |
| exclusive use (`kAudioDevicePropertyHogMode`) | input with sound in it |

The numbers behind the names, which the web pages do not show, come from N1 (ADR-1257). Probe R540
prints them on a Mac; until it has run, each is `pending-probe`, except those that D2 shows.

One thread for each device calls the callbacks, and one thread for all tells listeners, unless the program
names a run loop for that. When a stop returns, the callback is over (ADR-1259). A callback that comes after
its time is told as `kAudioDeviceProcessorOverload`, and the next one begins where there is time again. Streams
of input are in the lists of a callback without data, like those that it does not use.

When the service restarts, the framework connects again, makes the program's streams anew, goes on
calling the callbacks, and tells listeners of `kAudioHardwarePropertyServiceRestarted` (ADR-1261).

Phase 3 comes before the service, so the framework is built against the service's core in the same
process, with a device that exists only in the test. Phase 4 puts messages between the two.

## The service

`/usr/sbin/coreaudiod`, started by launchd with its first message and kept alive, user `_coreaudiod`.
The names `com.apple.audio.audiohald` and `com.apple.audio.coreaudiod` are what macOS programs and
their sandbox rules ask for (`pending-probe`, R541); by ADR-840 we take them.

- **Threads.** One for control, which may take memory and time. One for each running device, with the
  time-constraint policy, which may not: it gets its orders through a queue of one writer and one
  reader, and hands back what it no longer uses, for the other to free.
- **Messages.** Ours, in Mach messages (ADR-1260), with a fixed layout that one plain C file reads (as ADR-650).
  An answer is sent without waiting. Who does not take its notifications is told once that it missed
  some, and asks again.
- **The program's ring.** The service makes the memory. Everything in it that the program can write is
  taken once, compared with the limits, and then used; no address and no length ever comes from it.
  Samples may be any bits.
- **A card that disappears.** The device's thread ends, the device leaves the list, programs hear
  `kAudioDevicePropertyDeviceIsAlive` and the new default device. Output units and queues for "the
  default output" move there, in about 100 ms. With no device left, there is no default, queues pause.
- **A card that stops moving.** When the position stands still for 200 ms, the driver is asked to start
  the stream again; after three times within ten seconds the device counts as gone.
- **A card that nobody uses** runs on for a second, so that a program that starts again soon finds it
  running, and is stopped then.
- **Settings.** The default devices, and the rate, format, volume and mute of the last 64 devices by their
  UID, in one small file that is replaced whole. A file that cannot be read means defaults.
- **Limits.** 32 devices and 256 programs. A program has one stream to a device, in which the framework has
  added up all its callbacks (ADR-1258), so it can take no more than 32 rings. Above that, an error and nothing else.

### Who may play and record

| | Rule |
|---|---|
| Play | the user who owns the console, root, and system accounts. Others may connect and their time runs, but they are silent until the console is theirs. Who it is comes from the audit token of the message |
| Change volume, rate, default device | the same, without the "but" |
| Exclusive use | the same; it ends with the program |
| Record | nobody. There is no way yet for the user to allow it |
| Open the driver | the service, by entitlement. No other program reaches a card's memory or its controls |

*Recording is refused* means: the service never starts an input stream, no message makes one, and the
entitlement that would open an input engine is not given to the service either. Input devices are in
the list, because programs choose from it. What a program gets when it starts one all the same has to
be what it gets on a Mac whose user said no; that is probe R547. Until it has run, starting input
returns an error, which no program can take for silence in the room. The change that allows recording
is one decision of its own, with the service that asks the user.

## AudioToolbox.framework

- **Converters**: PCM to PCM with all of the core, `AudioConverterFillComplexBuffer` with its rules about
  packets, priming and the end of input.
- **Files**: `AudioFile`, `ExtAudioFile`, `AudioFileStream` over `libaudiofile`.
- **Queues**: output, on an output unit; timelines; volume, rate and levels. Input refuses as above.
- **Audio units**: the component registry, and `auou/ahal`, `auou/def `, `auou/sys `, `auou/genr`,
  `aumx/mcmx`, `aumx/mxmx`, `aufc/conv`. Components of others are not loaded in these phases.
- **System sounds**: played by the program that asks, on the system output. GRAPHYX ships an alert sound
  of its own, computed by a program in the tree; none of Apple's.

## The driver

`hda.c` holds registers, the command ring and its answers, the graph of a codec's widgets, the choice
of a path from a pin to a converter, formats, stream descriptors and the position. It includes no
kernel header and reaches the card through a table of functions: read, write, time, delay, barriers.
`HDAudioDevice` and `HDAudioEngine` are classes of IOAudioFamily around it.

- **The card is hostile.** Every answer is checked; a node is visited once; lists of connections have a
  length limit; counts are limited to what the specification can address. A position outside of the ring
  is not used. Each wait has an end, and after it the controller is reset, at most three times.
- **Memory.** The ring of samples, the command rings and the lists are made when the driver starts, below
  4 GiB when the card says it needs that. Reading and writing follow ADR-578.
- **Engine and service.** The engine's own user client gives the service the ring, writable, and the
  page of times, readable. So the service writes samples in the card's format straight to where the
  card reads them: no copy, no call for each cycle, and no floating point in the kernel (ADR-1247).
- **Interrupts** are messages only (ADR-201).
- **Volume** uses the codec's amplifier where the path has one, and the core where not.
- **Jacks**: headphones in a jack take the sound from the speakers, when the codec reports them.
- **Sleep**: streams stop, the codec goes to D3, and after waking the controller is set up from nothing.

Codecs are driven by what they say of themselves. Tables of faults of single machines are not written
from other projects' tables, and none exist until somebody has such a machine.

## How each part is tested

| Part | Test | On |
|---|---|---|
| sound core | `Tests/host/audiocore_*`: all 16- and 24-bit values, all formats, layouts, filters measured against double precision, vectors equal to scalar, sanitizers; `audiocore_bench` | host, both processors |
| files | `Tests/host/audiofile`: our files read back, files built by hand from the specifications, F2; every length cut short; fuzzers for WAV, AIFF, CAF and FLAC | host |
| service's core | `Tests/host/coreaudiod`: a model of a device and programs on a clock the test turns. Programs that hang, stop inside a cycle, come late, change their ring while it is read, die; a device that drifts, jumps, stands still, goes. Every frame that leaves is compared with what it must be. Messages are fuzzed | host |
| CoreAudio, AudioToolbox | `Tests/userland/CoreAudio`, `Tests/userland/AudioToolbox`: exports equal the written list; behaviour from the documentation and the probes | GRAPHYX |
| driver's core | `Tests/host/hda`: a model of a controller and codecs that answers late, twice, wrongly or never, has loops in its graph, and is pulled out at each access in turn; a fuzzer plays the card | host |
| everything | `Tests/boot/smoke-audio.sh`: QEMU with `intel-hda` and `hda-output` writes what it hears to a WAV file. A program plays a known signal; the file must have it, whole, without a gap, at the right pitch and level. Then two programs, one that hangs, the service killed, the card unplugged | x86_64 and arm64, 1 and 4 processors |
| speed | `audiocore_bench` and the service with 1 to 256 programs under load on all processors, gaps counted in the WAV file | host and boot |

Code that reads files, card data or messages runs 24 process-hours under the address and undefined
behaviour sanitizers without a finding before it is merged, and 60 seconds in CI.

## Questions for a real Mac

| Probe | Asks |
|---|---|
| R540 `audio/constants` | the value of every public constant and the size and offsets of every public structure we declare |
| R541 `audio/service` | the service's path, user, job keys and Mach names, as `launchctl print` shows them |
| R542 `audio/objects` | classes, owners, scopes and properties of the system, the built-in devices, their streams and controls; which can be set; errors for wrong sizes and unknown objects |
| R543 `audio/callback` | the three time stamps and their flags, intervals, the state of the buffers, the thread's policy, which thread stops and starts return on |
| R544 `audio/listeners` | on which thread listeners run, whether changes are joined, what comes when a value is set to itself |
| R545 `audio/latency` | latency, safety offset, range and default of the buffer size for the built-in output |
| R546 `audio/overload` | what a program hears that overruns its time once, and always |
| R547 `audio/input-denied` | what starting input gives when the user has refused the microphone: errors, and the contents of buffers |
| R548 `audio/converter` | formats and errors of `AudioConverter`, packets and priming, and the response, noise and speed of each quality, and the matrices between layouts |
| R549 `audio/speed` | processor time of `coreaudiod` and of a program with 1, 8 and 32 streams |
| R550 `audio/files` | types, chunks and properties that `AudioFile` writes and accepts |
| R551 `audio/queue` | order of callbacks, priming, stop at once and at the end, times |
| R552 `audio/units` | components, their descriptions, default formats, properties and errors of the output and mixer units |
| R553 `audio/system-sound` | completion, several at once, limits of length and format |
| R554 `audio/default-device` | what an output unit and a queue do when the default device changes or goes |
| R555 `audio/volume` | the curve between scalar and decibel volume |
| R556 to R559 | free |

## Phases

| Phase | Branch | Needs from others |
|---|---|---|
| 0 design | `wp/audio-0` | |
| 1 sound core | `wp/audio-1...` | |
| 2 files | `wp/audio-2...` | |
| 3 CoreAudio | `wp/audio-3...` | CoreFoundation, libdispatch, blocks: in the tree |
| 4 service | `wp/audio-4...` | launchd: `MachServices`, `KeepAlive`, in the tree. IOKit.framework is not built; the service makes its few kernel calls from `device.defs`, as the window server does, until it is |
| 5 AudioToolbox | `wp/audio-5...` | |
| 6 driver | `wp/audio-6...` | ECAMHostBridge, IOPCIFamily: in the tree |
| 7 speed and quality | `wp/audio-7...` | |

## Open points

- Whether xnu's time-constraint threads keep S = 48 frames on real machines. The riskiest assumption:
  it is measured as soon as there is a service, with a device that only counts.
- Sound in virtual machines other than QEMU, USB and Bluetooth devices, HDMI: not in these phases. The
  service knows only the engines of IOAudioFamily, so a driver for them adds nothing to it.
- Who is at the console: no login program gives `/dev/console` away yet (ADR-661). Until one does,
  root and system accounts are heard, and ordinary users where a test gives it to them.
