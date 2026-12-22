# Sandbox for the Symbian toolchain: the 2008-era SDK scripts and the
# gnupoc tools want old gcc/perl/openssl; the CodeSourcery compiler is i686.
FROM ubuntu:14.04
RUN dpkg --add-architecture i386 && apt-get update && \
    DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      build-essential autoconf automake libtool pkg-config \
      libssl-dev zlib1g-dev libc6:i386 libstdc++6:i386 zlib1g:i386 \
      perl unzip bzip2 patch flex bison file python && \
    rm -rf /var/lib/apt/lists/*
WORKDIR /work
