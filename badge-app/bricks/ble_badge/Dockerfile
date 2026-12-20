FROM python:3.12-slim-bookworm
WORKDIR /service
COPY service/requirements.txt ./requirements.txt
RUN pip install --no-cache-dir -r requirements.txt
COPY service/ ./
CMD ["python", "-u", "ble_service.py"]
