<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Sound: progress

The state of the work that [audio.md](audio.md) describes, kept so that it can be continued after a
break. It is updated in the same commit as the work.

## Finished

- **Phase 0, design**: `audio.md`, ADR-1230 to ADR-1253.
- **Phase 1, step 1**: formats and the conversion of samples, with SSE2, AVX2 and NEON forms;
  `Tests/host/audiocore_convert`, `audiocore_bench`. 24-bit samples stay scalar with SSE2 alone, for
  want of a byte shuffle. Putting channels beside each other and apart is left to the compiler's own
  vectors: loops written by hand were not faster.
- **Phase 1, step 2**: mixing, volume, tails and dither; `Tests/host/audiocore_mix`. No loops by hand:
  the compiler's vectors add 7,000 million samples a second.
- **Phase 1, step 3**: channel layouts and matrices; `Tests/host/audiocore_layout`. Tags 100 to 146 have
  the numbers of Apple's published Core Audio Format Specification. Later ones have published names and
  orders but no published numbers, so they are refused until R540 has printed them.
- **Phase 1, step 4**: rates; `Tests/host/audiocore_rate`, and more rows in `audiocore_bench`. Worst
  values of seven pairs of rates, and the speed of 44.1 to 48 kHz stereo with AVX2 on a shared x86_64
  machine, in times as fast as the sound:

  | Quality | Ripple | Distortion and noise | Leak from above | Speed |
  |---|---|---|---|---|
  | low | 0.0007 dB | -93 dB | -85 dB | 2,170 |
  | medium | 0.0001 dB | -115 dB | -104 dB | 1,100 |
  | high | 0.00001 dB | -137 dB | -125 dB | 960 |
  | max | 0.000001 dB | -144 dB | -144 dB | 330 |

  Rates without a small ratio run at about a third of that: 360 at medium.
- **Phase 2, step 1**: `Libraries/libaudiofile` with WAV, RF64 and BW64;
  `Tests/host/audiofile_wav`, and `audiofile_fuzz` for every type of file.
- **Phase 2, step 2**: AIFF and AIFF-C; `Tests/host/audiofile_aiff`. Only mono and stereo layouts are
  written: how macOS stores another one in these files is not published (R550).
- **Phase 2, step 3**: CAF with linear, mu-law and A-law samples; `Tests/host/audiofile_caf`. Packets of
  compressed formats are refused until there is a decoder for one.
- **Phase 2, step 4**: FLAC, read only; `Tests/host/audiofile_flac` with an encoder of its own, which
  draws every choice of the format by lot. Lost or damaged blocks are silence of the right length. Run
  by hand with `check <files>` over F2 (439 MB, so not in this repository): all 64 files of its subset
  folder, and the five of `uncommon` that keep one format, give the samples that their MD5 asks for.
  Files that change their format in the middle stop giving sound there. 44.1 kHz stereo with 16 bits
  decodes at about 900 times the speed of the sound, 192 kHz stereo with 24 bits at 150, on a shared
  x86_64 machine.
- **Phase 2, step 5**: names and markers, `audio_text.h`; `Tests/host/audiofile_text`. Texts of all types
  have the words of CAF files as keys. Those of WAV files have no stated encoding, which the reader says.
  FLAC files give their comments and the mask of channels in them, but not their cue sheets.
- **Phase 2, step 6**: `Libraries/libalac`, the decoder of Apple Lossless; `Tests/host/alac`, `alac_fuzz`.
  Besides, outside the repository, packets that Apple's published encoder made of eight files of F2 (1 to
  8 channels, 16 to 32 bits) came back bit for bit. 44.1 kHz stereo with 16 bits decodes at about 530
  times the speed of the sound on a shared x86_64 machine; Apple's decoder runs at 320 there. Nothing joins it
  to the files of step 7 yet; AudioToolbox does (phase 5).
- **Phase 2, step 7**: files with packets, `audio_packets.h`: CAF, and MPEG-4 (M4A, M4B, MP4), read only;
  `Tests/host/audiofile_packets`. The files are made by the tests from the published descriptions; none
  from a Mac was read. Files in fragments (`moof`) and the track numbers of MPEG-4 files are left out.
- **Phase 2, step 8**: MP3, its two older layers, and AAC as ADTS: where the packets are, and what LAME and
  Fraunhofer's encoder say about the whole file; `Tests/host/audiofile_streams`. Nothing in these files
  says for certain how many packets there are. A file whose first packet begins later than 64 KiB behind
  its tags is not recognised.
- **Phase 2, step 9**: `Libraries/libmp3` around minimp3 (ADR-1255); `Tests/host/mp3`, `mp3_fuzz`. Besides,
  outside the repository, the recordings that minimp3's project tests with were decoded through our
  reader: every regular one is within half a step of 16 bits of its reference (about 101 dB). They are not
  in the repository, as their licence is not clear. 44.1 kHz stereo at 128 kbit/s decodes at about 1,600
  times the speed of the sound on a shared x86_64 machine.
- **Phase 2, step 10**: the texts of ID3 tags, versions 1 and 2.2 to 2.4, in MP3 and ADTS files; part of
  `Tests/host/audiofile_streams`. They are given as the file has them, with how their letters are stored.
  Not read: tags in chunks of WAV and AIFF files, tags of APE, and genres that are numbers.
- **Phase 3, step 1**: the public headers of CoreAudioTypes and CoreAudio, 885 constants with their numbers
  (ADR-1257), and probe R540, which prints them on a Mac; `Tests/host/coreaudio_headers`. Not declared yet:
  `AudioServerPlugIn.h`, `AudioDriverPlugIn.h`, `CATapDescription.h` and the two functions for taps.
- **Phase 3, step 2**: the line through the times of a card, the page that shows it to programs, and the ring in
  which a program leaves its sound: `audio_clock.h`, `audio_ring.h`; `Tests/host/audiocore_clock`. With times that
  are up to 20 microseconds wrong, the line is less than 10 off after ten seconds, and the rate less than
  10 in a million. Half a ring can be read, as the program writes in the other half.
- **Phase 3, step 3**: messages, `audio_message.h`, and what the service knows, `Services/coreaudiod/src/core/hub.c`:
  devices, streams, volume and mute, their properties, who uses them, exclusive use, and the default
  device; `Tests/host/coreaudiod_hub`, `coreaudiod_fuzz`. Not there: data sources, jacks, icons, settings on
  disk, and processes as objects.
- **Phase 3, step 4**: the mixer, `Services/coreaudiod/src/core/mixer.c`; `Tests/host/coreaudiod_mixer` runs it between
  programs and a card on a clock that the test turns: forty programs are summed exactly, one that hangs
  or is late leaves the others untouched, and no gap, stop or volume makes a step.
- **Phase 3, step 5**: the functions of CoreAudio.framework, 44 exports: objects, properties, listeners,
  callbacks by function and by block, times, and the names from before objects. `Tests/host/coreaudio_framework` plays
  through the service's core on a clock that the test turns; `coreaudio_threads` runs the real threads under the
  thread sanitizer while cards are pulled out; `Tests/userland/CoreAudio` compares the exports. Until phase 4
  every question on GRAPHYX is answered with `kAudioHardwareNotRunningError`. Not there: `AudioDeviceRead`, the
  two functions for sources of a run loop, aggregate devices.
- **Phase 4, step 1**: the rest of the service's core: `engine.c`, the clock and the mixer of one card with its
  own thread, which takes orders from a queue; `control.c`, which answers programs, starts a card for the first
  and stops it after the last, starts one again that stands still, and gives up one that does not come back;
  `settings.c`. `Tests/host/coreaudiod_control` on a clock that the test turns, `coreaudiod_threads` with the real
  threads under the thread sanitizer, and `coreaudiod_settings_fuzz`.
- **Phase 4, step 2**: the service itself under launchd: Mach messages (ADR-1260), real-time threads, the file of
  the settings, the user at the screen; CoreAudio.framework talks to it. `Tests/boot/smoke-audio.sh` boots it with
  two cards that exist only in the test, and compares what reaches them frame by frame: programs one after the
  other and at once, one that hangs, a user who is not at the screen, 5,000 strange messages, the service killed,
  a card pulled out. The service has no real card until phase 6.
- **Phase 4, step 3**: programs go on when the service was restarted (ADR-1261): devices keep their numbers, and the
  framework connects again, opens its streams and tells listeners. `Tests/host/coreaudio_framework` and
  `coreaudiod_hub` check it with a service that begins anew, and the boot test kills the service under a program.

## Next

- **Phase 2**: 24 process-hours of the fuzzers over all files and codecs, before the first of these pull
  requests is merged.
- **Phase 5**: AudioToolbox.framework: first its headers and the converters, then files, audio units, queues and
  system sounds.

## Rules to remember

- Branches `wp/audio-<step>`, pushed once. A step that needs one that is not merged yet starts from its
  branch, and its pull request names it as base.
- Before a push: `Tools/ci/check-format.sh`, `check-spdx.sh`, `check-layout.sh`,
  `check-commit-subjects.sh origin/main..HEAD` and `Tests/gates/planted.sh`.
- Readers of files, messages and card data: 24 process-hours of fuzzing before the merge.
- MP3, AAC and Apple Lossless: the owner has read the report and allowed all three (ADR-1243). AAC stays
  separate, so that it can be held back while its patents are looked at.

## Not verified

- Every claim of `audio.md` about delay, and about the cost of the service and the driver. The test's cards ask for
  sound 30 ms ahead, because QEMU wakes threads late.
- That threads of sound wake within the service's margin of 1.7 ms (ADR-1234). In QEMU 99 of 100 woke within 0.8 ms
  on x86_64 with four processors and nothing else running, 3.2 ms on arm64, and 5 ms on a busy host; at worst 1.6,
  8 and 11 ms. Only a real machine can answer it.
- The boot test with four processors on a host that is busy with other work: it fails there, as QEMU then does not
  run the system's processors often enough.
- How loud macOS plays one channel on two loudspeakers, and two on one: we use 1 and 0.707 (R548).
- The numbers of the tags 147 (in order) and 0xffff (unknown), and of label 45: not in a published
  document that was found (R540).
- What macOS does when a callback is stopped while it runs, and on which threads listeners run (R543, R544).
- Every claim about macOS marked `pending-probe`. R540 is written; none of R540 to R555 has run.
- Intel's specification was read only in parts so far; the driver's section is checked against it in
  phase 6.
- Real sound hardware: none is available to this work.
- libaudiocore on arm64 ran under qemu only, not on a processor.
