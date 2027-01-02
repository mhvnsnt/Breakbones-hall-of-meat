"""Make the console's films from the player's own ones: H.264 and AAC in MP4, 960x544, with bars where the shape differs.

  python me_cook_films.py <the game's TdGame/Movies> <output> FRA [INT ...]

A film with one sound for each language is written once for each language that is asked. On resume, probe existing
outputs before keeping them. The output is a part of the player's data: it never goes into a repository.
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
from fractions import Fraction
from pathlib import Path

# The sound track of a language has the number 5 + its place here (00ac7800).
LANGUAGES = ("INT", "FRA", "ITA", "DEU", "ESN", "RUS", "JPN", "POL")
VOICES_FROM = 6  # films with so many tracks have one for each language (00ac8140)
WANTED = re.compile(r"(scene_\d\d|loading\w+|attract_movie|startupmovie)$")
WIDTH, HEIGHT, THREADS = 960, 544, 3


def plan(name, streams, languages):
    """The outputs of one film: (language, group of the volume, number of its sound stream or None)."""
    sounds = [s for s in streams if s["codec_type"] == "audio"]
    if len(sounds) < VOICES_FROM:
        return [("-", "MovieEffects" if sounds else "", sounds[0]["index"] if sounds else None)]
    by_id = {int(s["id"], 16): s["index"] for s in sounds}
    missing = [n for n in languages if 5 + LANGUAGES.index(n) not in by_id]
    if missing:
        raise SystemExit(f"{name}: no sound in {', '.join(missing)}")
    return [(n, "MovieVoice", by_id[5 + LANGUAGES.index(n)]) for n in languages]


def command(ffmpeg, source, sound, rate, output):
    # Square pixels: the picture keeps its shape, black fills the rest.
    shape = (f"scale=w='min({WIDTH},2*trunc({HEIGHT}*dar/2))':h='min({HEIGHT},2*trunc({WIDTH}/dar/2))':flags=lanczos,setsar=1,"
             f"pad={WIDTH}:{HEIGHT}:(ow-iw)/2:(oh-ih)/2,format=yuv420p")
    line = [ffmpeg, "-v", "error", "-y", "-threads", str(THREADS), "-i", source, "-map", "0:v:0"]
    line += ["-map", f"0:{sound}", "-c:a", "aac", "-b:a", "160k", "-ac", "2", "-ar", "48000"] if sound is not None else []
    return line + ["-vf", shape, "-c:v", "libx264", "-profile:v", "main", "-level", "3.1", "-preset", "medium", "-crf", "20",
                   "-maxrate", "4M", "-bufsize", "4M", "-g", "60", "-bf", "2", "-refs", "3", "-r", str(rate), "-threads", str(THREADS),
                   "-map_metadata", "-1", "-movflags", "+faststart", "-f", "mp4", output]


def probe(ffprobe, path, count_packets=False):
    flags = ["-count_packets"] if count_packets else []
    run = subprocess.run([ffprobe, "-v", "error", *flags, "-show_streams", "-of", "json", path], capture_output=True, text=True, check=True)
    if count_packets and run.stderr.strip():
        raise ValueError(run.stderr.strip())
    return json.loads(run.stdout)["streams"]


def video(streams):
    return next(s for s in streams if s["codec_type"] == "video")


def usable(ffprobe, path, seconds, rate, with_sound):
    """Check what the player will open before listing a cached or freshly encoded file."""
    try:
        # faststart puts the full duration and sample counts before the payload.
        # Even a truncated file may have a completely intact header.
        streams = probe(ffprobe, path, count_packets=True)
        picture = video(streams)
        audio = [s for s in streams if s["codec_type"] == "audio"]
        return (len(streams) == 1 + int(with_sound) and len(audio) == int(with_sound)
                and all(int(s["nb_read_packets"]) == int(s["nb_frames"]) > 0 for s in streams)
                and picture["codec_name"] == "h264" and picture["profile"] == "Main" and picture["level"] == 31
                and (picture["width"], picture["height"], picture["pix_fmt"]) == (WIDTH, HEIGHT, "yuv420p")
                and abs(float(picture["duration"]) - seconds) <= .1
                and abs(Fraction(picture["r_frame_rate"]) - rate) <= Fraction(1, 100000)
                and all(a["codec_name"] == "aac" and a["channels"] == 2 and int(a["sample_rate"]) == 48000
                        for a in audio))
    except (subprocess.CalledProcessError, StopIteration, KeyError, ValueError, ZeroDivisionError, TypeError):
        return False


def main():
    args = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    args.add_argument("movies", type=Path)
    args.add_argument("output", type=Path)
    args.add_argument("languages", nargs="+", choices=LANGUAGES)
    args.add_argument("--ffmpeg", default="ffmpeg")
    args.add_argument("--ffprobe", default="ffprobe")
    args = args.parse_args()
    if os.name == "nt":
        import ctypes
        ctypes.windll.kernel32.SetPriorityClass(ctypes.windll.kernel32.GetCurrentProcess(), 0x40)  # idle, also for the children
    else:
        os.nice(19)
    args.output.mkdir(parents=True, exist_ok=True)
    rows, total = [], 0
    for source in sorted(args.movies.iterdir()):
        name = source.stem.lower()
        if source.suffix.lower() != ".bik" or not WANTED.match(name):
            continue
        streams = probe(args.ffprobe, source)
        seconds = float(video(streams)["duration"])
        rate = Fraction(video(streams)["r_frame_rate"])
        if rate > 30.01:  # what the console shows; no film of the game has more
            raise SystemExit(f"{name}: {rate} pictures a second")
        for language, group, sound in plan(name, streams, args.languages):
            target = args.output / (name + ("" if language == "-" else "_" + language.lower()) + ".mp4")
            if not target.is_file() or not usable(args.ffprobe, target, seconds, rate, sound is not None):
                partial = target.with_suffix(".part")
                subprocess.run(command(args.ffmpeg, source, sound, rate, partial), check=True)
                if not usable(args.ffprobe, partial, seconds, rate, sound is not None):
                    raise SystemExit(f"{target.name}: incompatible streams or timing, expected {seconds:.3f} s at {rate} fps")
                partial.replace(target)
            size = target.stat().st_size
            total += size
            rows.append((name, f"{seconds:.3f}", group, language, target.name))
            print(f"{target.name}\t{seconds:.1f} s\t{size / 2**20:.1f} MiB", flush=True)
        lines = source.with_suffix(".txt")
        if lines.exists():
            shutil.copyfile(lines, args.output / f"{name}.txt")
    table = "name\tseconds\tsound\tlanguage\tfile\n" + "".join("\t".join(r) + "\n" for r in rows)
    (args.output / "films.tsv").write_text(table, encoding="utf-8", newline="\n")
    print(f"total\t{len(rows)} films\t{total / 2**20:.1f} MiB")


if __name__ == "__main__":
    sys.exit(main())
