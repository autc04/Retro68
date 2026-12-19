#!/bin/bash

#
# install-universal-interfaces.sh
#
# Optionally download and attempt to install the universal interfaces from
# a Macbinary disk image containing the Interfaces&Libraries directory
#
# Usage:
#    install-universal-interfaces.sh <tempdir> <filename>
#
# Decompress the Macbinary image at <tempdir>/<filename> into
# <tempdir>/InterfacesAndLibraries in the correct format for
# interfaces-and-libraries.sh.
#
# Run it from the Retro68 build directory, or with the toolchain/bin
# directory of a Retro68 build in the PATH.
#

set -e

TMPDIR=$1
FILENAME=$2

# File names on the HFS disk image are encoded in MacRoman. Convert them to
# UTF-8 before creating them on the host file system, which may reject
# MacRoman bytes (e.g. APFS on macOS) or display them incorrectly.
# "MACINTOSH" is MacRoman's charset name in both glibc and libiconv (macOS);
# glibc does not accept the name "MACROMAN".
HFSCHARSET=MACINTOSH

function hfsNameToUnix()
{
    printf '%s' "$1" | iconv -f $HFSCHARSET -t UTF-8
}

if ! command -v iconv > /dev/null;
then
    echo "iconv not found, it is needed to convert MacRoman file names to UTF-8"
    exit 1
fi

# Tools needed from a Retro68 build: ConvertDiskImage (Retro68 host tools)
# and Retro68's copy of hfsutils. Look for them in ./toolchain/bin first, which
# is where build-toolchain.bash installs them by default when this script is
# run from the build directory, then in the PATH.
REQUIRED_TOOLS="ConvertDiskImage hmount hls hcopy humount"
LOCALTOOLS="$PWD/toolchain/bin"

if [[ -d "$LOCALTOOLS" ]];
then
    PATH="$LOCALTOOLS:$PATH"
fi

MISSING_TOOLS=""
for TOOL in $REQUIRED_TOOLS; do
    if ! command -v $TOOL > /dev/null;
    then
        MISSING_TOOLS="$MISSING_TOOLS $TOOL"
    fi
done

if [[ -n "$MISSING_TOOLS" ]];
then
    echo "Could not find these tools from a Retro68 build:$MISSING_TOOLS"
    echo "Run this script from your Retro68 build directory (the one containing"
    echo "toolchain/bin), or add the toolchain/bin directory to your PATH."
    exit 1
fi

echo "Using ConvertDiskImage from $(dirname "$(command -v ConvertDiskImage)")"

if [[ ! -f $TMPDIR/$FILENAME ]];
then
    echo "$TMPDIR/$FILENAME not found"
    exit 1
fi

echo "Decompressing $FILENAME..."
ConvertDiskImage $TMPDIR/$FILENAME $TMPDIR/$FILENAME.img
echo "Decompression complete"

# Copy over Interfaces&Libraries files
echo "Copying Interfaces&Libraries files..."
hmount $TMPDIR/$FILENAME.img

# Find Interfaces&Libraries directory, get recursive directory listing
HFSINTERFACESANDLIBSDIR=`hls -R | grep 'Interfaces&Libraries:$'`
IFS="$(printf '\n')"
echo "Found Interfaces&Libraries at $HFSINTERFACESANDLIBSDIR"
FILES=`hls -FR1 $HFSINTERFACESANDLIBSDIR`

UNIXINTERFACESANDLIBSDIR=$TMPDIR/InterfacesAndLibraries
mkdir -p $UNIXINTERFACESANDLIBSDIR

# Parse results: first line is the HFS path, following lines contain one file
# per line terminated by an empty line
while IFS= read -r LINE; do
    if [[ $LINE == :* ]];
    then
       # If it starts with : then it is a HFS path
       HFSPATH=$LINE
       UNIXRELPATH=$(echo "$HFSPATH" | sed "s#$HFSINTERFACESANDLIBSDIR##g" | sed "s#:#/"#g)
       UNIXRELPATH=$(hfsNameToUnix "$UNIXRELPATH")
       UNIXPATH="$UNIXINTERFACESANDLIBSDIR/$UNIXRELPATH"

       # Make UNIX directory
       mkdir -p $UNIXPATH
    else
       # If it ends with : it is a directory so ignore (we will find it during the descent)
       if [[ ! $LINE == *: ]];
       then
           # If it isn't empty, it must be a filename
           if [[ ! -z $LINE ]];
           then
               HFSFULLPATH="$HFSPATH$LINE"
               UNIXFULLPATH="$UNIXPATH$(hfsNameToUnix "$LINE")"

               echo "Copying $HFSFULLPATH to $UNIXFULLPATH"
               if [[ $HFSPATH == *SharedLibraries: ]];
               then
                   # interfaces-and-libraries.sh can detect and use PPC libraries in
                   # MacBinary format
                   hcopy -m $HFSFULLPATH $UNIXFULLPATH.bin
               else
                   # Otherwise copy files in raw format
                   hcopy -r $HFSFULLPATH $UNIXFULLPATH
               fi
           fi
       fi
    fi
done <<< "$FILES"

# Unmount image
humount
