# webconfigd — on-device WebConfig daemon recipe.
#
# Builds the C++ daemon with CMake straight from the repository this layer sits
# in (externalsrc), so the layer needs no source tarball. It runs as a non-root
# user with a hardened systemd unit (webconfigd.service) and talks to systemd
# over D-Bus, authorised by polkit (50-webconfigd.polkit.rules).
# Needs meta-openembedded/meta-oe (nlohmann-json, spdlog, yaml-cpp, argon2, ...).

SUMMARY = "SoCcentric on-device web configuration daemon"
DESCRIPTION = "Browser-based device configuration UI for embedded Linux; one C++ daemon, TLS."
HOMEPAGE = "https://soccentric.example/webconfig"
LICENSE = "MIT"
LIC_FILES_CHKSUM = "file://LICENSE;md5=faed9bcc3b178f3d68ef2a8a4f3ad0bc"

WEBCONFIG_SRC := "${@os.path.normpath(d.getVar('THISDIR') + '/../../..')}"

SRC_URI = " \
    file://webconfigd.service \
    file://webconfigd.env \
    file://50-webconfigd.polkit.rules \
"

inherit cmake externalsrc pkgconfig systemd useradd

EXTERNALSRC = "${WEBCONFIG_SRC}"

DEPENDS = "drogon jsoncpp util-linux zlib openssl c-ares brotli sqlite3 yaml-cpp \
    nlohmann-json argon2 systemd spdlog"

EXTRA_OECMAKE = "-DWEBCONFIG_TESTS=OFF -DWEBCONFIG_WERROR=OFF"

# --- Runtime user (non-root, spec §4.8) --------------------------------------
WEBCONFIG_USER = "webconfig"
WEBCONFIG_GROUP = "webconfig"
USERADD_PACKAGES = "${PN}"
USERADD_PARAM:${PN} = "-r -M -d /var/lib/webconfig -s /usr/sbin/nologin ${WEBCONFIG_USER}"
GROUPADD_PARAM:${PN} = "-r ${WEBCONFIG_GROUP}"

# --- Installed files ---------------------------------------------------------
# cmake.bbclass installs ${bindir}/webconfigd.
do_install:append() {
    # Data partition owned by the runtime user (config.db, certs).
    install -d -o ${WEBCONFIG_USER} -g ${WEBCONFIG_GROUP} ${D}/var/lib/webconfig

    # Hardened systemd unit + environment. With externalsrc the SRC_URI files
    # are still fetched into WORKDIR.
    install -d ${D}${systemd_system_unitdir}
    install -m 0644 ${WORKDIR}/webconfigd.service ${D}${systemd_system_unitdir}/
    install -d ${D}${sysconfdir}/default
    install -m 0644 ${WORKDIR}/webconfigd.env ${D}${sysconfdir}/default/webconfigd

    # polkit rule granting the daemon the limited D-Bus actions it needs.
    install -d ${D}${datadir}/polkit-1/rules.d
    install -m 0644 ${WORKDIR}/50-webconfigd.polkit.rules \
        ${D}${datadir}/polkit-1/rules.d/50-webconfigd.rules
}

SYSTEMD_SERVICE:${PN} = "webconfigd.service"
SYSTEMD_AUTO_ENABLE:${PN} = "enable"

# Pull in CA certs for TLS verification against upstream (OTA) servers.
RDEPENDS:${PN} = "ca-certificates"
# systemd is the supervisor (D-Bus actions via polkit).
RRECOMMENDS:${PN} = "systemd polkit"
