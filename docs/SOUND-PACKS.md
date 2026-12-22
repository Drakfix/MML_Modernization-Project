# Sound packs

The Recompiled engine can play your own WAV files in place of the game's sound effects, voice
lines and cutscene recordings. The game's files are not changed.

## Making a pack

1. In the start menu, hold Y (controller or keyboard) to open the **Developer** page and set
   **Sound dump** to On (or `[sounds] dump=1` in `mml.ini`). Then start the game once.

   Every sound is written to `Modernization\sounds\dump` (about 300 MB; the start takes a few
   seconds longer that one time):

   | Folder | Contents |
   |---|---|
   | `effects` | Sound effects |
   | `voices` | Voice lines |
   | `cutscenes` | Cutscene recordings |
   | `voices-japanese`, `cutscenes-japanese` | The same with the Japanese voices, if they are on |

2. Make your version of a sound and save it anywhere in `Modernization\sounds` except the `dump`
   folder, for example `Modernization\sounds\my-pack\1806E_000_7bd8eeae.wav`.
3. Keep the last 8 characters of the name. They identify the sound; the rest is free.
4. Start the game again.

A folder whose name starts with `_` or ends with `.off` is skipped. **Sound packs** on the Developer
page turns all packs off. To write the dump again, delete its folders.

## Files

- WAV, PCM (8 to 32 bits) or float, any sample rate, mono or stereo.
- `mml.log` names each replacement that plays and each file that can't be used.

## Length

- **Effects:** any length.
- **Voice lines:** in conversations, the next line waits for a longer one. Lines started by a
  scene itself can still be cut off by the next one. Animations do not wait.
- **Cutscene recordings:** each one holds the music, voices and effects of a whole scene. Keep the
  original's length and timing: the scene does not wait, and the recording stops where the
  original ends.

## Music

Replace the files in `BGM`. A loop saved in the WAV file is used, or `BGM\loops.ini`:

```ini
[loops]
MUSIC07 = 12.5 90.1
```

The times are the loop's start and end in seconds. The music setting has to be **Original**.
