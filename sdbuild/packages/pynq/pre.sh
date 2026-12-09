#!/bin/bash

set -x
set -e

target=$1
pynqoverlays_dir=$target/usr/local/share/pynq-venv/lib/python3.12/site-packages/pynq/overlays
script_dir="$( cd "$( dirname "${BASH_SOURCE[0]}" )" && pwd )"

# 1. Copy files from build area to the qemu environment
sudo git clone --recursive $BUILD_ROOT/PYNQ  $target/home/xilinx/pynq_git
sudo mkdir -p $target/home/xilinx/pynq_git/dist

for dependency in PYNQ_METADATA PYNQ_UTILS; do
    artifact=${!dependency:-}
    if [ -n "$artifact" ]; then
        destination="$target/home/xilinx/pynq_git/dependencies/$dependency"
        sudo mkdir -p "$destination"
        sudo cp -L -- "$artifact" "$destination/"
    fi
done

sudo cp $script_dir/pynq_hostname.sh $target/usr/local/bin
sudo cp $script_dir/boardname.sh $target/etc/profile.d


# 2. Create and copy the REVISION file
release_version="4.1.0"
release_codename="Hamilton"
echo "Release ${release_version} (${release_codename}) $(date +'%Y_%m_%d') $(git rev-parse --short=7 --verify HEAD)" \
	> $BUILD_ROOT/PYNQ/REVISION

# 2b. Keep os-release and lsb-release consistent with REVISION. The base rootfs
# can be a prebuilt tarball created by an older release, in which case the
# os-release/lsb-release patches applied when it was created are stale and the
# image reports the previous version (e.g. 4.0.0 Verona in a 4.1.0 image).
os_release=$target/usr/lib/os-release
if [ -f "$os_release" ]; then
    sudo sed -i \
        -e "s/^VERSION=.*/VERSION=\"${release_version} (${release_codename})\"/" \
        -e "s/^VERSION_ID=.*/VERSION_ID=\"${release_version}\"/" \
        -e "s/^VERSION_CODENAME=.*/VERSION_CODENAME=${release_codename}/" \
        "$os_release"
fi
lsb_release=$target/etc/lsb-release
if [ -f "$lsb_release" ]; then
    sudo sed -i \
        -e "s/^DISTRIB_RELEASE=.*/DISTRIB_RELEASE=v${release_version}/" \
        -e "s/^DISTRIB_CODENAME=.*/DISTRIB_CODENAME=${release_codename}/" \
        "$lsb_release"
fi

if [ ${PYNQ_BOARD} != "Unknown" ]; then
	cd ${PYNQ_BOARDDIR}
	if git tag > /dev/null 2>&1 && [ $? -eq 0 ]; then
		echo "Board $(date +'%Y_%m_%d')"\
			"$(git rev-parse --short=7 --verify HEAD)"\
			"$(git config --get remote.origin.url)"\
			>> $BUILD_ROOT/PYNQ/REVISION
	fi
fi

sudo cp -rf $BUILD_ROOT/PYNQ/REVISION $target/home/xilinx/REVISION
sudo cp -rf $BUILD_ROOT/PYNQ/REVISION $target/boot/REVISION
if [ -d /usr/local/share/fatfs_contents ]; then
    sudo cp -rf $BUILD_ROOT/PYNQ/REVISION /usr/local/share/fatfs_contents/REVISION
fi


# 3. Deliver the board's overlays and notebooks. These are read from the board
# directory itself, which holds the built bitstream or PDI that is not in git.
if [ -d "$PYNQ_BOARDDIR" ] && [ "$PYNQ_BOARD" != "Unknown" ]; then

    overlays=$(find -L "$PYNQ_BOARDDIR" -maxdepth 2 \
        \( -iname '*.bit' -o -iname '*.pdi' \) ! -iname '*_boot.pdi' \
        -printf '%h\n' | sort -u)

    for ol in $overlays ; do
        ol_name=$(basename "$ol")
        sudo mkdir -p "$pynqoverlays_dir/$ol_name"
        for f in "$ol"/*.bit "$ol"/*.pdi "$ol"/*.hwh "$ol"/*.py "$ol"/*.dtbo ; do
            [ -f "$f" ] || continue
            # A boot PDI is loaded by the platform, not by an overlay.
            case "$(basename "$f")" in *_boot.pdi) continue ;; esac
            sudo cp -fL "$f" "$pynqoverlays_dir/$ol_name/"
        done

        if [ -d "$ol/notebooks" ]; then
            sudo mkdir -p "$target/home/xilinx/pynq_git/notebooks/$ol_name"
            sudo cp -fLr "$ol/notebooks/"* "$target/home/xilinx/pynq_git/notebooks/$ol_name"
        fi
    done

    if [ -d "$PYNQ_BOARDDIR/notebooks" ]; then
        sudo mkdir -p "$target/home/xilinx/pynq_git/notebooks"
        sudo cp -fLr "$PYNQ_BOARDDIR/notebooks/"* "$target/home/xilinx/pynq_git/notebooks"
    fi
fi

# 4. Deliver PYNQ python source distribution for installation
if [ -n "$REBUILD_PYNQ_SDIST" ]; then
    echo "

    Warning ... setting REBUILD_PYNQ_SDIST will result in several bitstream and bsp builds
                      please rerun Makefile without REBUILD_PYNQ_SDIST set using latest PYNQ source
                      distribution on PYPI at: https://pypi.org/project/pynq/#files
    "
    sleep 10

    # build bitstream, microblazes' bsps and binaries
    rsync -a --delete --exclude='__pycache__' --exclude='*.pyc' \
        "$ROOTDIR/../pynq/" "$BUILD_ROOT/PYNQ/pynq/"
    cd $BUILD_ROOT/PYNQ
    rm -f dist/pynq-*.tar.gz
    make -f build.mk
    sudo cp dist/*.tar.gz $target/home/xilinx/pynq_git/dist
else
    # using prebuilt sdist with non-external board
    # nothing to do except copy sdist to target folder
    sudo cp ${PYNQ_SDIST} $target/home/xilinx/pynq_git/dist	
fi
