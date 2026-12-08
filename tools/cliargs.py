"""The command line of a tool from a short table: the module's docstring as the help text, one row per option."""
import argparse


def parser(doc, *options):
    """An ArgumentParser showing `doc` as written, with `options` added (see add)."""
    return add(argparse.ArgumentParser(description=doc, formatter_class=argparse.RawDescriptionHelpFormatter), *options)


def add(ap, *options):
    """Each option is (flag, help text) for a plain value, or (flag, dict of add_argument keywords) for anything
    else. -> ap."""
    for flag, spec in options:
        ap.add_argument(flag, **(spec if isinstance(spec, dict) else {"help": spec}))
    return ap
