#!/bin/bash
#
# Compile script for SkylineRev kernel

# Colors
NC='\033[0m'
RED='\033[0;31m'
LRD='\033[1;31m'
LGR='\033[1;32m'
YLW='\033[0;33m'

# Trap for Ctrl+C
handle_interrupt() {
    echo -e "\n${YLW}Build interrupted by user. Exiting...${NC}"
    DIFF=$SECONDS
    TIME_INT="$((DIFF / 60)) minute(s) and $((DIFF % 60)) second(s)"
    echo "BUILD_DURATION=$TIME_INT"
    exit 130
}
trap handle_interrupt SIGINT

# Device
DEVICE="${1:-}"
if [ "$#" -gt 0 ]; then
    shift
fi

# Flags handling
ZIP_FLAG=false
DTBS_FLAG=false
KSU_FLAG=false
RECOVERY_FLAG=false

for arg in "$@"; do
    case "$arg" in
        -z)    ZIP_FLAG=true ;;
        -dtbs) DTBS_FLAG=true ;;
        -ksu) KSU_FLAG=true ;;
        -recovery) RECOVERY_FLAG=true ;;
        *)
            echo -e "${RED}Error: Unknown option: $arg${NC}"
            exit 1
            ;;
    esac
done

# Output usage help
if [ -z "$DEVICE" ]; then
  echo -e "${RED}Error: No device specified!${NC}"
  echo -e "Usage: ./build.sh <device_name> [-dtbs] [-ksu] [-recovery] [-z]"
  echo -e "Example: ./build.sh device (just compiles)"
  echo -e "Example: ./build.sh device -dtbs (compiles DTBs only)"
  echo -e "Example: ./build.sh device -z (compiles and generates zip)"
  echo -e "Example: ./build.sh deen -ksu -z (builds with KSU root)"
  echo -e "Example: ./build.sh potter -recovery (uses potter_recovery_defconfig)"
  exit 1
fi

# Dependency Check
check_deps() {
    echo -e "${YLW}########### Checking Dependencies ############${NC}"
    local deps=("zip" "curl" "git" "make" "python3" "sha256sum" "jq" "perl" "bc" "flex" "bison" "openssl")
    for dep in "${deps[@]}"; do
        if ! command -v "$dep" &> /dev/null; then
            echo -e "${RED}Error: $dep is not installed. Please install it to continue.${NC}"
            exit 1
        fi
    done

    echo -e "${LGR}Dependencies: OK!${NC}"
}

# Date
TM=$(date '+%Y%m%d-%H%M')

kernel_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
cd "$kernel_dir" || exit 1
objdir="${kernel_dir}/out"
anykernel=$HOME/anykernel
# Set TOOLCHAIN_DIR to reuse an existing Clang 18 installation.
toolchain_dir="${TOOLCHAIN_DIR:-${kernel_dir}/clang}"
kernel_name="SkylineRev"
KSU_REV="${KSU_REF:-HEAD}"
ksu_dir="${KSU_DIR:-${XDG_CACHE_HOME:-$HOME/.cache}/SkylineRev/KSU}"


root_suffix=""
if [ "$KSU_FLAG" = true ]; then
    root_suffix="-KSU"
fi
# -recovery builds <device>_recovery_defconfig instead of <device>_defconfig.
config_name="$DEVICE"
recovery_suffix=""
if [ "$RECOVERY_FLAG" = true ]; then
    config_name="${DEVICE}_recovery"
    recovery_suffix="-Recovery"
fi
zip_name="${kernel_name}-${DEVICE}${recovery_suffix}${root_suffix}-${TM}.zip"
anykernel_repo="https://github.com/SHANDZIN/AnyKernel3.git"

# deen and ali boot a kernel with the DTBs appended. The other devices boot a
# plain Image.gz and take the DTBs from a dt.img, as their device trees do.
case "$DEVICE" in
    deen|ali)
        SEPARATED_DT=false
        KERNEL_TARGETS=(Image.gz-dtb)
        ;;
    *)
        SEPARATED_DT=true
        KERNEL_TARGETS=(Image.gz dtbs)
        ;;
esac
KERNEL_IMAGE="${objdir}/arch/arm64/boot/${KERNEL_TARGETS[0]}"
DT_IMAGE="${objdir}/arch/arm64/boot/dt.img"

# Same dtbTool arguments as the device trees pass.
case "$DEVICE" in
    potter) DTBTOOL_ARGS=(--force-v3 --motorola 1) ;;
    *)      DTBTOOL_ARGS=(--motorola 0) ;;
esac

LOG_FILE="${kernel_dir}/build_log.txt"

# Defconfigs may live under configs/vendor or directly under configs.
if [ -f "${kernel_dir}/arch/arm64/configs/vendor/${config_name}_defconfig" ]; then
    export CONFIG_FILE="vendor/${config_name}_defconfig"
elif [ -f "${kernel_dir}/arch/arm64/configs/${config_name}_defconfig" ]; then
    export CONFIG_FILE="${config_name}_defconfig"
else
    echo -e "${RED}Error: ${config_name}_defconfig not found!${NC}"
    exit 1
fi

# Compiler setup (Clang 18 and LLVM tools).
setup_toolchain() {
    if [ ! -d "$toolchain_dir" ]; then
        echo "Clang 18 not found! Cloning to $toolchain_dir..."
        if ! git clone --depth=1 --single-branch -b 18 \
            https://gitlab.com/ThankYouMario/android_prebuilts_clang-standalone \
            "$toolchain_dir"; then
            echo "Cloning failed! Aborting..."
            exit 1
        fi
    fi

    local tool
    for tool in clang clang++ ld.lld llvm-ar llvm-nm llvm-objcopy \
                llvm-objdump llvm-readelf llvm-size llvm-strip; do
        if [ ! -x "$toolchain_dir/bin/$tool" ]; then
            echo -e "${RED}Error: Missing tool: $toolchain_dir/bin/$tool${NC}"
            exit 1
        fi
    done

    export PATH="$toolchain_dir/bin:$PATH"
    local clang_version
    clang_version=$("$toolchain_dir/bin/clang" --version) || exit 1
    if [[ "$clang_version" != *"clang version 18."* ]]; then
        echo -e "${RED}Error: Expected Clang 18 in $toolchain_dir.${NC}"
        exit 1
    fi
    echo -e "${LGR}######### Compiler Version #########${NC}"
    echo -e "${YLW}Using: ${clang_version%%$'\n'*}${NC}"
}

export ARCH=arm64
export SUBARCH=arm64
export LLVM=1
export LLVM_IAS=1
export CC=clang
export CROSS_COMPILE=aarch64-linux-gnu-
export CROSS_COMPILE_ARM32=arm-linux-gnueabi-
export CROSS_COMPILE_COMPAT=arm-linux-gnueabi-

# Keep the same toolchain for config, kernel, DTBs and exported headers.
MAKE_ARGS=(
    O="$objdir"
    ARCH="$ARCH"
    LLVM=1
    LLVM_IAS=1
    CROSS_COMPILE="$CROSS_COMPILE"
    CROSS_COMPILE_ARM32="$CROSS_COMPILE_ARM32"
    CROSS_COMPILE_COMPAT="$CROSS_COMPILE_COMPAT"
    HOSTCFLAGS=-fcommon
)

clean_all() {
    echo -e "${YLW}########### Cleaning Output Directory ############${NC}"
    rm -rf "${objdir}" "$LOG_FILE" *.zip
}

setup_ksu() {
    local required="$KSU_FLAG"
    local revision
    # DTBs-only mode may reuse a previous root-enabled configuration.
    if [ "$DTBS_FLAG" = true ] && [ -f "${objdir}/.config" ] &&
       grep -q '^CONFIG_KSU=y$' "${objdir}/.config"; then
        required=true
    fi
    [ "$required" = true ] || return 0

    if [ -e "${kernel_dir}/drivers/kernelsu" ] &&
       [ ! -L "${kernel_dir}/drivers/kernelsu" ]; then
        echo -e "${RED}Error: drivers/kernelsu is not a symlink. Move it aside first.${NC}"
        exit 1
    fi
    if [ ! -d "$ksu_dir/.git" ]; then
        if [ -e "$ksu_dir" ]; then
            echo -e "${RED}Error: $ksu_dir exists and is not a KSU checkout.${NC}"
            exit 1
        fi
        mkdir -p "$(dirname -- "$ksu_dir")" || exit "$?"
        git clone https://github.com/Baka-SU/BakaSU.git "$ksu_dir" || exit "$?"
    fi
    if [ -n "$(git -C "$ksu_dir" status --porcelain)" ]; then
        echo -e "${RED}Error: KSU checkout has local changes; preserve them before changing revisions.${NC}"
        exit 1
    fi
    git -C "$ksu_dir" fetch origin "$KSU_REV" || exit "$?"
    revision=$(git -C "$ksu_dir" rev-parse --verify 'FETCH_HEAD^{commit}') || exit "$?"
    git -C "$ksu_dir" checkout --quiet --detach "$revision" || exit "$?"
    if [ ! -f "$ksu_dir/kernel/Kconfig" ] ||
       [ ! -f "$ksu_dir/kernel/Kbuild" ]; then
        echo -e "${RED}Error: Selected revision does not contain the KSU kernel driver.${NC}"
        exit 1
    fi
    ln -sfn "$ksu_dir/kernel" "${kernel_dir}/drivers/kernelsu" || exit "$?"
    echo -e "${LGR}KSU: $revision (cache: $ksu_dir)${NC}"
}

configure_ksu() {
    local config="${objdir}/.config"
    local option
    if [ "$KSU_FLAG" = true ]; then
        echo -e "${YLW}Enabling KSU (manual hooks, built-in)...${NC}"
        "${kernel_dir}/scripts/config" --file "$config" \
            -e KSU_EXTERNAL -e KSU -e KSU_MANUAL_HOOK -d KSU_TRACEPOINT_HOOK -d KSU_SUSFS \
            -e KSU_MANUAL_HOOK_AUTO_SETUID_HOOK \
            -e KSU_MANUAL_HOOK_AUTO_INITRC_HOOK \
            -e KSU_MANUAL_HOOK_AUTO_INPUT_HOOK || exit "$?"
    else
        "${kernel_dir}/scripts/config" --file "$config" -d KSU_EXTERNAL -d KSU || exit "$?"
    fi
    make -s "${MAKE_ARGS[@]}" olddefconfig || exit "$?"
    if [ "$KSU_FLAG" = true ]; then
        for option in KSU_EXTERNAL KSU KSU_MANUAL_HOOK KALLSYMS_ALL \
                      KSU_MANUAL_HOOK_AUTO_SETUID_HOOK \
                      KSU_MANUAL_HOOK_AUTO_INITRC_HOOK \
                      KSU_MANUAL_HOOK_AUTO_INPUT_HOOK; do
            if ! grep -qx "CONFIG_${option}=y" "$config"; then
                echo -e "${RED}Error: CONFIG_${option} was not enabled. Check kernel dependencies.${NC}"
                exit 1
            fi
        done
    elif grep -q '^CONFIG_KSU=[ym]$' "$config"; then
        echo -e "${RED}Error: KSU is enabled without -ksu.${NC}"
        exit 1
    fi
}

make_defconfig() {
    SECONDS=0
    echo -e "${LGR}########### Generating Defconfig ############${NC}"

    # Generates the base defconfig using the same LLVM tools as the build.
    make -s "${MAKE_ARGS[@]}" "$CONFIG_FILE" || exit "$?"
    configure_ksu
}

compile_headers() {
    echo -e "${YLW}########### Compiling Headers ############${NC}"
    local HDR_PATH="${objdir}/arch/arm64/boot/usr"
    make -j"$(nproc --all)" "${MAKE_ARGS[@]}" \
         INSTALL_HDR_PATH="$HDR_PATH" headers_install || return "$?"
    find "$HDR_PATH" -type f \( -name ".install" -o -name "..install.cmd" \) -delete
    echo -e "${LGR}Compiled and cleaned headers in: $HDR_PATH${NC}"
}

build_dt_image() {
    echo -e "${LGR}########### Generating dt.img ############${NC}"
    local dtbtool="${objdir}/dtbtool"
    clang -O2 -w -o "$dtbtool" "${kernel_dir}/scripts/dtbtool/dtbtool.c" || exit "$?"
    rm -f "$DT_IMAGE"
    # 2048 is BOARD_KERNEL_PAGESIZE; dtbTool reads the DTBs with the built dtc.
    "$dtbtool" "${DTBTOOL_ARGS[@]}" -o "$DT_IMAGE" -s 2048 \
        -p "${objdir}/scripts/dtc/" "${objdir}/arch/arm64/boot/dts/" || exit "$?"
    if [ ! -s "$DT_IMAGE" ]; then
        echo -e "${RED}Error: dt.img was not generated: $DT_IMAGE${NC}"
        exit 1
    fi
}

compile() {
    echo -e "${LGR}########### Compiling kernel ############${NC}"
    local TEMP_LOG=$(mktemp)
    set -o pipefail
    make -j"$(nproc --all)" "${MAKE_ARGS[@]}" "${KERNEL_TARGETS[@]}" 2>&1 | tee "$TEMP_LOG"

    local exit_status=$?
    set +o pipefail

    # A successful make must also produce the requested flashable image.
    if [ "$exit_status" -eq 0 ] && [ ! -s "$KERNEL_IMAGE" ]; then
        echo "Error: ${KERNEL_TARGETS[0]} was not generated: $KERNEL_IMAGE" | tee -a "$TEMP_LOG"
        exit_status=1
    fi

    if [ $exit_status -ne 0 ]; then
        [ $exit_status -eq 130 ] && exit 130
        echo -e "${RED}Error: Compilation failed! Generating log...${NC}"
        mv "$TEMP_LOG" "$LOG_FILE"
        echo -e "${YLW}Build log saved locally: $LOG_FILE${NC}"
        exit $exit_status
    else
        rm -f "$TEMP_LOG"
        echo -e "${LGR}Kernel compiled successfully!${NC}"
    fi
}

compile_dtbs() {
    echo -e "${LGR}########### Compiling DTBs only ############${NC}"
    local TEMP_LOG=$(mktemp)
    set -o pipefail
    make -j"$(nproc --all)" "${MAKE_ARGS[@]}" dtbs 2>&1 | tee "$TEMP_LOG"

    local exit_status=$?
    set +o pipefail

    if [ $exit_status -ne 0 ]; then
        [ $exit_status -eq 130 ] && exit 130
        echo -e "${RED}Error: DTB compilation failed! Generating log...${NC}"
        mv "$TEMP_LOG" "$LOG_FILE"
        exit $exit_status
    else
        rm -f "$TEMP_LOG"
        echo -e "${LGR}DTBs compiled successfully!${NC}"
    fi

    echo -e "${YLW}### Generated DTBs:${NC}"
    find "${objdir}/arch/arm64/boot/dts" -name "*.dtb" | sort
}

completion() {
    if [[ -s "$KERNEL_IMAGE" ]]; then
        echo -e "${LGR}######### Packaging AnyKernel3 #########${NC}"
        rm -rf "$anykernel"
        git clone --depth=1 --single-branch "$anykernel_repo" -b "$DEVICE" "$anykernel" || return "$?"
        cp -f "$KERNEL_IMAGE" "$anykernel/" || return "$?"
        # AnyKernel3 replaces the dt of the boot image when it finds dt.img.
        if [ "$SEPARATED_DT" = true ]; then
            cp -f "$DT_IMAGE" "$anykernel/" || return "$?"
        fi
        cd "$anykernel" || exit 1
        zip -r9 AnyKernel.zip * -x .git README.md \*placeholder || return "$?"
        cp AnyKernel.zip "$kernel_dir/$zip_name" || return "$?"
        cd "$kernel_dir" || exit 1
        rm -rf "$anykernel"

        echo -e "${LGR}#############################################${NC}"
        echo -e "${LGR}####### Kernel packaged successfully! #######${NC}"
        echo -e "${LGR}#############################################${NC}"

        # Generation SHA256
        echo -e "${YLW}Generating SHA256 checksum...${NC}"
        SHA256=$(sha256sum "$zip_name" | awk '{print $1}')
        echo -e "${YLW}SHA256 Checksum: ${NC}${SHA256}"

        # Upload to Gofile if user selected YES before build
        if [ "$DO_UPLOAD" = true ]; then
            echo -e "${YLW}Checking Gofile status...${NC}"
            SERVER=$(curl -s https://api.gofile.io/servers | jq -r '.data.servers[0].name // "store1"')
            echo -e "${YLW}Uploading ZIP to ${SERVER}...${NC}"
            RESPONSE=$(curl -# -L -F "file=@$zip_name" "https://${SERVER}.gofile.io/contents/uploadfile")

            # Validation
            if echo "$RESPONSE" | jq -e '.status == "ok"' >/dev/null 2>&1; then
                DOWNLOAD_LINK=$(echo "$RESPONSE" | jq -r '.data.downloadPage')
                echo -e "${LGR}Download Link: ${NC}${DOWNLOAD_LINK}"
            else
                echo -e "${RED}Upload failed!${NC}"
            fi
        else
            echo -e "${YLW}Gofile upload skipped as requested.${NC}"
        fi
    fi
}

# Execution
check_deps

# Fail before compiling, not after, when there is no packaging branch.
if [ "$ZIP_FLAG" = true ] &&
   ! git ls-remote --exit-code --heads "$anykernel_repo" "refs/heads/$DEVICE" >/dev/null; then
    echo -e "${RED}Error: Cannot find the '$DEVICE' branch in $anykernel_repo.${NC}"
    exit 1
fi

setup_toolchain
setup_ksu

DO_UPLOAD=false
COMPILE_HDR=false

if [ "$ZIP_FLAG" = true ]; then
    # Prompt for Gofile upload
    echo -ne "${YLW}Do you want to upload the final ZIP to Gofile after compilation? (y/N): ${NC}"
    read -r UPLOAD_CHOICE
    case "$UPLOAD_CHOICE" in
        [yY][eE][sS]|[yY])
            DO_UPLOAD=true
            echo -e "${LGR}Upload enabled for this build.${NC}"
            ;;
        *)
            echo -e "${YLW}Upload disabled. The ZIP will only be generated locally.${NC}"
            ;;
    esac
else
    # Prompt for compile headers (skipped in DTBs-only mode)
    if [ "$DTBS_FLAG" != true ]; then
    echo -ne "${YLW}Do you want to compile headers? (y/N): ${NC}"
    read -r HDR_CHOICE
    case "$HDR_CHOICE" in
        [yY][eE][sS]|[yY])
            COMPILE_HDR=true
            echo -e "${LGR}Header compilation enabled.${NC}"
            ;;
        *)
            echo -e "${YLW}Header compilation skipped.${NC}"
            ;;
    esac
    fi
fi


SECONDS=0

# DTBs only: preserve output files and reuse the existing configuration.
if [ "$DTBS_FLAG" = true ]; then
    if grep -qx "CONFIG_MACH_MOTOROLA_${DEVICE^^}=y" "${objdir}/.config" 2>/dev/null; then
        echo -e "${YLW}Reusing the existing configuration in: ${objdir}${NC}"
        # Preserve the previous root choice unless explicitly enabling it.
        if [ "$KSU_FLAG" = true ]; then
            configure_ksu
        else
            if grep -q '^CONFIG_KSU=y$' "${objdir}/.config"; then
                "${kernel_dir}/scripts/config" --file "${objdir}/.config" -e KSU_EXTERNAL || exit "$?"
            fi
            make -s "${MAKE_ARGS[@]}" olddefconfig || exit "$?"
        fi
    else
        make_defconfig
    fi
    # DTBs left by another device would end up in this dt.img.
    if [ -d "${objdir}/arch/arm64/boot/dts" ]; then
        find "${objdir}/arch/arm64/boot/dts" -name "*.dtb" -delete
    fi
    compile_dtbs
    if [ "$SEPARATED_DT" = true ]; then
        build_dt_image
    else
        echo -e "${YLW}Note: $DEVICE boots Image.gz-dtb, which this mode does not rebuild.${NC}"
    fi
    DIFF=$SECONDS
    BUILD_TIME="$((DIFF / 60)) minute(s) and $((DIFF % 60)) second(s)"
    echo -e "\n${LGR}-------------------------------------------------------"
    echo -e "DTBs completed successfully in: $BUILD_TIME"
    echo -e "The generated files are located in: ${objdir}/arch/arm64/boot/dts/"
    echo -e "-------------------------------------------------------${NC}"
    cd "${kernel_dir}" || exit 1
    exit 0
fi

clean_all
make_defconfig
compile
if [ "$SEPARATED_DT" = true ]; then
    build_dt_image
fi

# Time build
DIFF=$SECONDS
BUILD_TIME="$((DIFF / 60)) minute(s) and $((DIFF % 60)) second(s)"

# compile() has verified that the kernel image exists and is not empty.
if [ "$ZIP_FLAG" = true ]; then
    completion || exit "$?"
else
    echo -e "\n${YLW}Info: Flag -z not detected. Compilation finished without generating ZIP.${NC}"
    if [ "$COMPILE_HDR" = true ]; then
        compile_headers || exit "$?"
    fi
fi

echo -e "The generated image is located at: $KERNEL_IMAGE"
if [ "$SEPARATED_DT" = true ]; then
    echo -e "The generated dt.img is located at: $DT_IMAGE"
fi
echo -e "\n${LGR}-------------------------------------------------------"
echo -e "Completed successfully in: $BUILD_TIME"
echo -e "-------------------------------------------------------${NC}"

cd "${kernel_dir}" || exit 1
