# Sound

## 3D sound: where the game hears from

The game's sound manager (`CAESoundManager`, 200 sounds) gives every playing sound, once per game frame,

    final volume = volume + distance attenuation + direction - headroom          (dB)

- **The listener is the camera**, as on the PS2: the camera's position, pushed up to 0.5 m along the view towards the
  player in the third-person views, and 2 m behind the camera in sniper, rocket launcher and first-person views. The
  free camera of the trainer moves the listener with it. The pan comes from the same camera-relative position.
- **Distance attenuation** is a table of the disc's code: no attenuation up to about 5 x the sound's distance factor
  (most sounds 1 - 3 m), then about -15 dB at 10 x, -30 dB at 20 x, -55 dB at 50 x, silent at 128 x.
- **Direction**: 0 dB in front of the camera, down to -6 dB behind it.
- Menu and interface sounds ("frontend") have no position and no attenuation.

After that, the audio hardware layer pulls the whole mix down by its loudest channel (so that the loudest sound plays
at 0 dB), smoothed over a few frames, before the SPU2 gets its voice volumes.

### Fixed: far sounds at full volume

A sound whose volume is the PS2's `-max` (a collision at zero speed: `20 log10(0)`, whose division by zero the PS2 FPU
answers with the largest negative number) was read by the host's floating-point compares as "not a number". On the
PS2 that sound is simply silent. Here the mix level took it for the loudest channel, then for every frame it lasted
dropped by 1.2 dB, and all other sounds were raised towards full volume - distant traffic, peds and impacts as loud as
the ones next to the camera, and the collision sound got a voice ahead of louder ones. Car scrapes and bumps produce
it many times a minute. The FPU compares now compare such values as the PS2 does (`docs/PS2RECOMP_PATCHES.md`;
`PS2X_FPU_CMP_IEEE=1` = the old host compare).

## Reporting a sound problem: `audio3d`

`audio3d` (control channel, `tools/gamectl.py audio3d [N|all]`) answers, after the next sound-manager update, with the
listener and the N loudest sounds (default 24), one per `|`:

    ok frame=2163 ms=104810 cam_mode=4 cam=(x y z) fwd=(...) player=(x y z) cam_player=3.6 listener=(x y z)
       hw_top=0.0/0.0 hw_nonfinite=0 hw_max=9427 used=6 far40=1 loud_far=0 not_at_entity=0 stale=0
    | #3 bank=42 sfx=1 ev=-1 ent=0106d4e4 vt=00662eb0 phys=0106d3b0 pos=(x y z) dist=17.6 sd=1.00 r=17.6 vol=-27.0
       att=-27.7 mike=-3.4 hr=0.8 final=-58.9 (check -58.9) d_player=18.1 age=0 ent_off=0.1

- `cam_mode`: the camera mode (4 behind the player on foot, 18 in a car, 7 / 8 / 16 sniper, rocket, first person).
- `listener`: where the game hears from (see above). `cam_player`: camera to player distance.
- `hw_top`: the level the mix is pulled down by (0 or more when all is well); `hw_nonfinite`: channels whose volume is
  not a host number; `hw_max`: the loudest channel volume sent on (SPU2 scale, at most 16383).
- Per sound: sound bank and sound, audio entity (and its class table `vt`), the entity it follows (`phys`), position,
  distance to the listener, distance factor `sd`, ratio `r`, the sound's own volume, the attenuation, the direction
  term, headroom, the final volume the game computed and `check` (the same from the numbers above), distance to the
  player, frames since its position was last set (`age`), and how far its entity has moved from it (`ent_off`).
- Flags: `FE` frontend sound; `LOUD-FAR` at least 40 m away and less than 6 dB under its own volume; `NOT-AT-ENTITY`
  more than 5 m from the entity it follows; `MISMATCH` the game's final volume differs from `check`.

The F9 bug capture puts `audio3d all` into `state.txt`. `SA_AUDIO_TRACE=1` prints a snapshot to the log every
`SA_AUDIO_TRACE_EVERY` updates (default 30), only sounds at least `SA_AUDIO_TRACE_MIN_DIST` metres away, and reports
at once any sound created with, or holding, a volume that is not a number (with the calling address) and any frame
whose hardware mix holds one; `audio3d trace on [every N] [min D]` / `audio3d trace off` switch the periodic part at
run time. Nothing of the game is wrapped until the first `audio3d` command or `SA_AUDIO_TRACE=1`.
