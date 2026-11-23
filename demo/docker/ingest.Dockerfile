FROM python:3.12-slim

ENV PYTHONUNBUFFERED=1 \
    PYTHONPATH=/app/server

WORKDIR /app

COPY server/app /app/server/app
COPY tools/receiver.py /app/tools/receiver.py
COPY tools/influx_writer.py /app/tools/influx_writer.py
COPY tools/session_log.py /app/tools/session_log.py

EXPOSE 9000 9101

CMD ["python", "/app/tools/receiver.py", \
     "--host", "0.0.0.0", \
     "--port", "9000", \
     "--status-host", "0.0.0.0", \
     "--status-port", "9101"]
