# ESP32 flasher tool — zero-dependency stdlib Python server.
# Build context: tools/flasher/ . Served behind the Caddy TLS proxy (docker-compose.yml).
FROM python:3.12-slim

# Run as a non-root user.
RUN useradd --system --create-home --uid 10001 flasher

WORKDIR /app

# Runtime assets only (see .dockerignore for exclusions: tests, users.json,
# firmware_store, caches). vendor/ holds the offline esptool-js bundle — required.
COPY --chown=flasher:flasher . /app

# Persistent data (firmware images + users.json) lives on a volume mounted here.
# Baking ownership in means the named volume inherits it on first creation.
RUN mkdir -p /data/firmware_store && chown -R flasher:flasher /data
VOLUME ["/data"]

USER flasher
EXPOSE 8000

# Liveness: the public login page must return 200 (no auth required).
HEALTHCHECK --interval=30s --timeout=5s --start-period=5s --retries=3 \
  CMD python -c "import urllib.request,sys; sys.exit(0 if urllib.request.urlopen('http://127.0.0.1:8000/login.html', timeout=4).status==200 else 1)"

CMD ["python", "server.py", "--host", "0.0.0.0", "--port", "8000", \
     "--store", "/data/firmware_store", "--users", "/data/users.json"]
