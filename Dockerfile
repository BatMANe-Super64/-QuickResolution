# Build image using the official Wii U toolchain and WUPS package.
FROM ghcr.io/wiiu-env/devkitppc:20260225

COPY --from=ghcr.io/wiiu-env/wiiupluginsystem:20260418 /artifacts $DEVKITPRO

COPY --from=ghcr.io/wiiu-env/libnotifications:20260404 /artifacts $DEVKITPRO

COPY --from=ghcr.io/wiiu-env/libfunctionpatcher:latest /artifacts $DEVKITPRO

WORKDIR /project
