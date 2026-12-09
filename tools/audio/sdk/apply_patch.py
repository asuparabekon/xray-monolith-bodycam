"""Check or apply the maintained acoustic patch to the pinned Steam Audio checkout."""
import argparse
from pathlib import Path
import subprocess

UPSTREAM = "480dd64f513cc8a6437e7d5b9eb0d3f1d30c2fac"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkout", type=Path)
    parser.add_argument("--apply", action="store_true", help="apply after checking; otherwise check only")
    args = parser.parse_args()
    checkout = args.checkout.resolve(strict=True)
    patch = Path(__file__).with_name("steam-audio-routes.patch")
    command = ["git", "-C", str(checkout)]
    head = subprocess.check_output(command + ["rev-parse", "HEAD"], text=True).strip()
    if head != UPSTREAM:
        parser.error(f"Expected upstream {UPSTREAM}; found {head}. Rebase and validate the patch explicitly.")
    reverse = subprocess.run(command + ["apply", "--reverse", "--check", str(patch)], capture_output=True)
    if reverse.returncode == 0:
        print("Patch already applied; existing edits left intact.")
        return
    subprocess.run(command + ["apply", "--check", str(patch)], check=True)
    if args.apply:
        subprocess.run(command + ["apply", str(patch)], check=True)
    print("Patch applied." if args.apply else "Patch applies cleanly; use --apply to apply it.")


if __name__ == "__main__":
    main()
