SUMMARY = "Drogon C++ HTTP application framework"
HOMEPAGE = "https://github.com/drogonframework/drogon"
LICENSE = "MIT"
LIC_FILES_CHKSUM = "file://LICENSE;md5=7c71438272f01c6d2953c9d598d080ff"

# gitsm: trantor is a submodule.
SRC_URI = "gitsm://github.com/drogonframework/drogon.git;protocol=https;nobranch=1"
SRCREV = "a22956b82b6b221ceeff83913c3014ce0d048555"
S = "${WORKDIR}/git"

inherit cmake pkgconfig

DEPENDS = "jsoncpp util-linux zlib openssl c-ares brotli"

EXTRA_OECMAKE = "-DBUILD_CTL=OFF -DBUILD_EXAMPLES=OFF -DBUILD_ORM=OFF \
    -DBUILD_YAML_CONFIG=OFF -DBUILD_REDIS=OFF -DBUILD_TESTING=OFF"
# Static libraries only: everything lands in -dev and -staticdev.
ALLOW_EMPTY:${PN} = "1"
