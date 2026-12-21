# ExpanCE emulator harness image: CEbox + the harness driver.
#
# Base image lwip-cebox:latest is LOCAL ONLY (not on any registry). It is an
# ubuntu:24.04 image with python3, the cebox binary at /usr/local/bin/cebox and
# a no-op /opt/shim/make. See harness/README.md ("Rebuilding lwip-cebox").
FROM lwip-cebox:latest

# Pillow lets `capture` assemble an animated GIF. Optional: if this layer fails
# (no network at build time) drop it; tools/emu.sh assembles GIFs host-side.
RUN apt-get update \
    && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends python3-pil \
    && rm -rf /var/lib/apt/lists/*

COPY expance_harness.py /opt/expance/expance_harness.py
# The shim prefers the live copy in the mounted client repo (/client/harness),
# so editing the harness never needs an image rebuild.
RUN printf '#!/bin/sh\nif [ -f /client/harness/expance_harness.py ]; then exec python3 /client/harness/expance_harness.py "$@"; fi\nexec python3 /opt/expance/expance_harness.py "$@"\n' > /usr/local/bin/expance-harness \
    && chmod +x /usr/local/bin/expance-harness

ENV EXPANCE_ROM=/rom/ce.rom \
    EXPANCE_LWIP=/lwip \
    EXPANCE_CLIENT=/client \
    EXPANCE_OUT=/out
WORKDIR /client
CMD ["expance-harness", "--help"]
