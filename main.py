from fastapi import FastAPI
from pydantic import BaseModel

app = FastAPI()

class Telemetry(BaseModel):
    temp: float
    alarmOn: bool
    ts: int | None = None
    node_mac: str | None = None

@app.post("/api/telemetry")
def telemetry(data: Telemetry):
    # TODO: lưu DB ở đây
    return {"ok": True}
