# Build context is the repository root:  docker build -f manager/Dockerfile .
FROM python:3.12-slim
RUN useradd --system --uid 10001 --home-dir /app stopbit && mkdir -p /data && chown stopbit /data
WORKDIR /app
COPY tools/stopbitlib.py /app/stopbitlib.py
COPY manager/stopbit_manager /app/stopbit_manager
COPY manager/web /app/web
ENV STOPBIT_DATA=/data STOPBIT_WEB=/app/web PYTHONDONTWRITEBYTECODE=1 PYTHONUNBUFFERED=1
USER stopbit
VOLUME /data
EXPOSE 8080
HEALTHCHECK --interval=60s --timeout=5s CMD python -c "import urllib.request,os;urllib.request.urlopen('http://127.0.0.1:%s/nonce' % os.environ.get('STOPBIT_PORT','8080'),timeout=4)"
CMD ["python", "-m", "stopbit_manager"]
