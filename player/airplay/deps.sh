#!/bin/sh
# Build only the protocol library, with the built-in DNS-SD responder.
# Pinned source trees live outside the project. Never reset a caller's checkout.
set -eu
base=${PLAYPOD_DEPS:-"$HOME/playpod-deps"}
mkdir -p "$base" build/air
checkout() {
    if [ ! -d "$base/$1" ]; then
        git clone --quiet --no-checkout "https://github.com/$2/$1.git" "$base/$1"
        git -C "$base/$1" checkout --quiet --detach "$3"
    fi
    if [ "$(git -C "$base/$1" rev-parse HEAD)" != "$3" ] || [ -n "$(git -C "$base/$1" status --porcelain)" ]; then
        echo "Use a clean $1 checkout at $3 or set PLAYPOD_DEPS to an empty directory." >&2
        exit 1
    fi
}
checkout UxPlay FDH2 026f9ba0a59d41002958e32f594c50d4be12c687
checkout libplist libimobiledevice 2626878a1e4cdaaaa108e399b24b71a78ffb0a3a
ux=$base/UxPlay/lib
pl=$base/libplist
cc=${AIRPLAY_CC:-"$PS5_PAYLOAD_SDK/bin/prospero-clang"}
# Build unmodified upstream C sources, as in the PS5 port by holdmysocks.
for src in "$pl"/src/*.c "$pl"/libcnary/node.c "$pl"/libcnary/node_list.c; do
    "$cc" -O2 -w -DHAVE_STRNDUP=1 -DHAVE_STRERROR=1 -DHAVE_GMTIME_R=1 -DHAVE_LOCALTIME_R=1 \
        -DHAVE_TIMEGM=1 -DHAVE_TM_TM_GMTOFF=1 -DHAVE_TM_TM_ZONE=1 -DLIBPLIST_STATIC \
        '-DPACKAGE_VERSION="2.7.0"' -I"$pl/include" -I"$pl/src" -I"$pl/libcnary/include" \
        -c "$src" -o "build/air/pl_$(basename "$src").o"
done
set --
if [ -z "${AIRPLAY_CC:-}" ]; then
    "$cc" -O2 -pthread -c player/airplay/ps5_netdb.c -o build/air/netdb.o
    set -- -Dgetaddrinfo=playpod_getaddrinfo -Dfreeaddrinfo=playpod_freeaddrinfo -Dpthread_create=playpod_pthread_create -DSYS_ENDIAN_H
fi
for src in "$ux"/*.c "$ux"/mdnsd/*.c "$ux"/llhttp/*.c "$ux"/playfair/*.c "$ux"/fairplay_v2/*.c; do
    "$cc" -O2 "$@" -DNOHOLD -DPLIST_210 -DPLIST_230 -DOPENSSL_API_COMPAT=0x10101000L \
        -I"$ux" -I"$ux/llhttp" -I"$ux/mdnsd" -I"$ux/playfair" -I"$ux/fairplay_v2" -I"$pl/include" -I"$OPENSSL_DIR/include" \
        -c "$src" -o "build/air/ux_$(basename "$src").o"
done
