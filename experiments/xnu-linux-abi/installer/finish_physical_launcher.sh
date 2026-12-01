#!/bin/sh
# Start Apple's credential prompts in a Terminal session inside Recovery.
set -eu
directory=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
exec /System/Applications/Utilities/Terminal.app/Contents/MacOS/Terminal \
    "$directory/../Resources/finish_physical_install.sh"
