FROM python:3.12-slim
COPY main.py friends.py /app/
USER nobody
CMD ["python", "-E", "-s", "/app/main.py"]
