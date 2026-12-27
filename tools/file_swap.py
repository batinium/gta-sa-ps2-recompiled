"""Several files changed over as one: all of the new ones, or all of the old ones, also when this program is killed in the middle.
Standard library only.

`<place>.<pid>.new` is a finished new file, `<place>.<pid>.old` the one it takes the place of. Before the first rename the list of both is
written into every folder concerned (JOURNAL); it goes when all is done. end_cut_off() reads a list that is still there: when every new file is
in its place the old ones go, else the old ones come back. A lock that ends with its process tells whether somebody still works there."""
import json
import os
import re
from slots import fcntl  # the one that also works on Windows

JOURNAL = "file_swap.json"
LOCK = "file_swap.lock"


class Busy(Exception):
    """Another copy of this program works in the folder."""


class Lock:
    """The folders for this process alone, until the end of the `with`; Busy when one is taken."""

    def __init__(self, folders):
        self.paths, self.held = sorted({os.path.join(os.path.realpath(f), LOCK) for f in folders}), []

    def __enter__(self):
        try:
            for path in self.paths:
                self.held.append((path, self.take(path)))
        except BaseException:
            self.__exit__()
            raise
        return self

    @staticmethod
    def take(path):
        while True:
            try:
                f = open(path, "a+")
            except PermissionError:  # Windows: being deleted by the one that held it
                raise Busy(path) from None
            try:
                fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
                if os.name == "nt" or os.path.samestat(os.fstat(f.fileno()), os.stat(path)):
                    return f
            except FileNotFoundError:
                pass  # the one that held it has just removed it: again, with a new file
            except OSError:
                f.close()
                raise Busy(path) from None
            f.close()

    def __exit__(self, *_):
        for path, f in self.held:
            if os.name == "nt":
                f.close()
            try:
                os.remove(path)
            except OSError:
                pass
            f.close()
        self.held = []


def new_name(place):
    return "%s.%d.new" % (place, os.getpid())


def swap(places):
    """Each of `places` gets its finished new_name() file. The caller holds the Lock of their folders. OSError when one of them can't be
    moved: then the old ones are back."""
    folders = sorted({os.path.dirname(p) for p in places})
    journals = []
    try:
        for folder in folders:
            entries = [[os.path.relpath(p, folder), os.path.exists(p)] for p in places]
            journals.append(os.path.join(folder, JOURNAL))
            with open(journals[-1] + ".part", "w", encoding="utf-8") as f:
                json.dump({"pid": os.getpid(), "files": entries}, f)
                f.flush()
                os.fsync(f.fileno())
        for journal in journals:
            os.replace(journal + ".part", journal)
        for place in places:
            if os.path.exists(place):
                os.replace(place, "%s.%d.old" % (place, os.getpid()))
            os.replace(new_name(place), place)
    except OSError:
        for folder in folders:
            settle_swap(folder)
        raise
    for folder in folders:
        settle_swap(folder)


def settle_swap(folder):
    """What a swap left in `folder` (locked): forward when all new files are in place, else back. False when a file can't be moved now."""
    journal = os.path.join(folder, JOURNAL)
    try:
        with open(journal, encoding="utf-8") as f:
            said = json.load(f)
        files = [(os.path.normpath(os.path.join(folder, rel)), had) for rel, had in said["files"]]
        ending = ".%d" % said["pid"]
    except FileNotFoundError:
        return True
    except (ValueError, KeyError, TypeError):
        os.remove(journal)  # not ours, or never finished: nothing was moved yet
        return True
    try:
        if any(os.path.exists(place + ending + ".new") for place, _ in files):
            for place, had in files:
                if os.path.exists(place + ending + ".old"):
                    os.replace(place + ending + ".old", place)
                elif not had and not os.path.exists(place + ending + ".new") and os.path.exists(place):
                    os.remove(place)
        for place, _ in files:
            for path in (place + ending + ".old", place + ending + ".new"):
                if os.path.exists(path):
                    os.remove(path)
        os.remove(journal)
    except OSError:  # Windows: a virus scanner has one open; the next start tries again
        return False
    return True


def end_cut_off(folder):
    """At the start of whatever reads `folder`: a swap that was cut off is brought to an end, and the new files of one that never got as
    far go. Nothing while another copy still works there."""
    try:
        names = os.listdir(folder)
    except OSError:
        return
    rest = [n for n in names if n == JOURNAL + ".part" or re.fullmatch(r".+\.\d+\.new", n)]
    if JOURNAL not in names and LOCK not in names and not rest:
        return
    folders = {folder}
    try:
        with open(os.path.join(folder, JOURNAL), encoding="utf-8") as f:
            folders |= {os.path.dirname(os.path.normpath(os.path.join(folder, rel))) for rel, _ in json.load(f)["files"]}
    except (OSError, ValueError, KeyError, TypeError):
        pass
    try:
        with Lock([f for f in folders if os.path.isdir(f)]):
            if settle_swap(folder):
                for name in rest:
                    if os.path.exists(os.path.join(folder, name)):
                        os.remove(os.path.join(folder, name))
    except (Busy, OSError):
        pass
