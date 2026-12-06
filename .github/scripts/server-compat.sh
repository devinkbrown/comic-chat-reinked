#!/bin/bash
# Builds and starts the IRC daemons the client compatibility test runs against.
#
#   server-compat.sh build <unrealircd|solanum|inspircd> <prefix>
#   server-compat.sh start <unrealircd|solanum|inspircd> <prefix>
#
# Sources are pinned: UnrealIRCd and InspIRCd by release tarball and SHA-256,
# Solanum (which has no releases) by commit. The configurations live in
# tests/servers/<daemon>/. Every daemon listens on 127.0.0.1:6667 only.
set -euo pipefail

UNREALIRCD_VERSION=6.2.8
UNREALIRCD_SHA256=d1f8ff18953aeeba1d55837167ed0fdd895d886796ba41a5884d9fe8babdc451
SOLANUM_COMMIT=b87fc7bb9c4b6a1c0e604adebb95b8096feb7c34
INSPIRCD_VERSION=4.12.1
INSPIRCD_SHA256=d88d16014349c572776d5dc0a55e4b28e61caba857b5fbee47c3a49ca1591fef

action=$1
server=$2
prefix=$(realpath -m "$3")
here=$(cd "$(dirname "$0")/../.." && pwd)
work=${RUNNER_TEMP:-/tmp}/ircd-src-$server
jobs=$(nproc 2>/dev/null || echo 2)

fetch() { # url sha256 file
	curl -fsSL --retry 3 -o "$3" "$1"
	echo "$2  $3" | sha256sum --check
}

build() {
	rm -rf "$work"
	mkdir -p "$work"
	cd "$work"
	case "$server" in
	unrealircd)
		fetch "https://www.unrealircd.org/downloads/unrealircd-$UNREALIRCD_VERSION.tar.gz" "$UNREALIRCD_SHA256" unrealircd.tar.gz
		tar -xzf unrealircd.tar.gz
		cd "unrealircd-$UNREALIRCD_VERSION"
		# The answers ./Config would ask for (extras/build-tests/nix/configs/default),
		# without GeoIP, remote includes or sanitizers.
		cat >config.settings <<EOF
BASEPATH="$prefix"
BINDIR="$prefix/bin"
DATADIR="$prefix/data"
CONFDIR="$prefix/conf"
MODULESDIR="$prefix/modules"
LOGDIR="$prefix/logs"
CACHEDIR="$prefix/cache"
DOCDIR="$prefix/doc"
TMPDIR="$prefix/tmp"
PRIVATELIBDIR="$prefix/lib"
MAXCONNECTIONS_REQUEST="auto"
NICKNAMEHISTORYLENGTH="2000"
GEOIP="none"
DEFPERM="0600"
SSLDIR=""
REMOTEINC=""
CURLDIR=""
NOOPEROVERRIDE=""
OPEROVERRIDEVERIFY=""
GENCERTIFICATE="0"
SANITIZER=""
EXTRAPARA=""
ADVANCED=""
EOF
		# The bundled argon2 is built with -march=native by default, which
		# crashes when the cached build lands on a runner with an older CPU.
		OPTTARGET=x86-64-v2 ./Config -quick
		make -j"$jobs"
		make install
		;;
	solanum)
		git init -q solanum
		cd solanum
		git remote add origin https://github.com/solanum-ircd/solanum.git
		git fetch -q --depth 1 origin "$SOLANUM_COMMIT"
		git checkout -q FETCH_HEAD
		git submodule update -q --init --recursive --depth 1
		meson setup build --prefix="$prefix" --buildtype=release
		meson compile -C build
		meson install -C build
		;;
	inspircd)
		fetch "https://github.com/inspircd/inspircd/archive/refs/tags/v$INSPIRCD_VERSION.tar.gz" "$INSPIRCD_SHA256" inspircd.tar.gz
		tar -xzf inspircd.tar.gz
		cd "inspircd-$INSPIRCD_VERSION"
		./configure --prefix="$prefix" --disable-auto-extras
		make -j"$jobs" install
		;;
	*)
		echo "unknown server $server" >&2
		exit 2
		;;
	esac
}

start() {
	local log="$prefix/compat-console.log"
	case "$server" in
	unrealircd)
		install -m 600 "$here/tests/servers/unrealircd/unrealircd.conf" "$prefix/conf/unrealircd.conf"
		# A throwaway certificate for the TLS listener (and for set::tls).
		mkdir -p "$prefix/conf/tls"
		openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 2 \
			-subj /CN=unreal.test -keyout "$prefix/conf/tls/server.key.pem" -out "$prefix/conf/tls/server.cert.pem" 2>/dev/null
		chmod 600 "$prefix/conf/tls/server.key.pem"
		"$prefix/bin/unrealircd" -F >"$log" 2>&1 &
		;;
	solanum)
		mkdir -p "$prefix/etc" "$prefix/logs"
		install -m 600 "$here/tests/servers/solanum/ircd.conf" "$prefix/etc/compat.conf"
		"$prefix/bin/solanum" -foreground -configfile "$prefix/etc/compat.conf" -pidfile "$prefix/compat.pid" >"$log" 2>&1 &
		;;
	inspircd)
		install -m 600 "$here/tests/servers/inspircd/inspircd.conf" "$prefix/conf/inspircd.conf"
		"$prefix/bin/inspircd" --nofork --nopid >"$log" 2>&1 &
		;;
	*)
		echo "unknown server $server" >&2
		exit 2
		;;
	esac
	echo $! >"$prefix/compat-daemon.pid"
	# Wait for the listener without connecting: UnrealIRCd counts every
	# connection against its per-IP limits.
	for _ in $(seq 1 60); do
		if ss -Hltn 'sport = :6667' | grep -q 6667; then
			echo "$server is listening on 127.0.0.1:6667"
			return 0
		fi
		if ! kill -0 "$(cat "$prefix/compat-daemon.pid")" 2>/dev/null; then
			echo "$server exited during startup:" >&2
			cat "$log" >&2
			exit 1
		fi
		sleep 1
	done
	echo "$server did not start listening:" >&2
	cat "$log" >&2
	exit 1
}

case "$action" in
build) build ;;
start) start ;;
*)
	echo "usage: $0 build|start unrealircd|solanum|inspircd prefix" >&2
	exit 2
	;;
esac
