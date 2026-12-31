ARG WORLD_IMAGE
FROM ${WORLD_IMAGE}
COPY --chmod=0755 LoginServer ConnectionServer /swg-main/build/bin/
COPY libmsquic.so.2 libnuma.so.1 /opt/swg-quic/
COPY --chmod=0755 launch.sh /opt/swg-quic/
ENTRYPOINT ["/opt/swg-quic/launch.sh"]
