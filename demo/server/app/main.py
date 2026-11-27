"""FastAPI entry point for the Human Demo pipeline (DATA-03)."""

from __future__ import annotations

import asyncio
import contextlib
import time
from contextlib import asynccontextmanager
from pathlib import Path

from fastapi import FastAPI, HTTPException, WebSocket, WebSocketDisconnect
from fastapi.middleware.cors import CORSMiddleware
from fastapi.responses import FileResponse
from fastapi.staticfiles import StaticFiles
from pydantic import BaseModel, Field

from .live import LivePipeline, Settings, Subscriber
from .sessions import SessionNameError, SessionNotFound, SessionStore

WEB_DIR = Path(__file__).resolve().parents[2] / "web"
COMMAND_PREFIXES = ("PRED:", "BEACON:", "TIME:", "CAL:", "SCALE:", "COLLAR:")


def _valid_command(command: str) -> bool:
    if command == "TARE":
        return True
    return any(
        command.startswith(prefix) and len(command) > len(prefix)
        for prefix in COMMAND_PREFIXES
    )


def _query_int(value: str | None) -> int | None:
    if value is None or value == "":
        return None
    try:
        return int(value)
    except ValueError:
        return None


def _query_float(value: str | None, default: float) -> float:
    if value is None or value == "":
        return default
    try:
        return float(value)
    except ValueError:
        return default


class ActivityBody(BaseModel):
    label: str = Field(min_length=1, max_length=64)
    confidence: float = Field(default=0.0, ge=0.0, le=1.0)
    probs: dict[str, float] = Field(default_factory=dict)
    metrics: dict = Field(default_factory=dict)
    source: str = Field(default="external", max_length=64)
    device_id: str | None = Field(default=None, max_length=32)


class CommandBody(BaseModel):
    command: str = Field(min_length=1, max_length=128)


def create_app(settings: Settings | None = None) -> FastAPI:
    resolved = settings or Settings.from_env()
    sessions = SessionStore(resolved.sessions_dir)

    @asynccontextmanager
    async def lifespan(app: FastAPI):
        pipeline = LivePipeline(resolved)
        app.state.pipeline = pipeline
        await pipeline.start()
        try:
            yield
        finally:
            await pipeline.stop()

    app = FastAPI(
        title="Soksat Human Demo API",
        version="0.3.0",
        description=(
            "DATA-03: TCP ingestion from the collar bridge, a flat live "
            "snapshot, a WebSocket telemetry stream, external activity "
            "results, command passthrough, JSONL recording access and the "
            "live dashboard at /."
        ),
        lifespan=lifespan,
    )
    origins = [item.strip() for item in resolved.cors_origins.split(",") if item.strip()]
    app.add_middleware(
        CORSMiddleware,
        allow_origins=origins or ["*"],
        allow_methods=["*"],
        allow_headers=["*"],
    )

    def pipeline() -> LivePipeline:
        return app.state.pipeline

    def active_session():
        session = pipeline().session
        return session.path if session is not None else None

    @app.get("/api/health")
    def health() -> dict:
        return {"status": "ok", "service": "human-demo-api"}

    @app.get("/api/status")
    def status() -> dict:
        return pipeline().status()

    @app.get("/api/live")
    def live() -> dict:
        return pipeline().live()

    @app.post("/api/activity")
    def post_activity(body: ActivityBody) -> dict:
        try:
            activity = pipeline().set_activity(
                body.label,
                body.confidence,
                probs=body.probs,
                metrics=body.metrics,
                source=body.source,
                device_id=body.device_id,
            )
        except ValueError as exc:
            raise HTTPException(status_code=400, detail=str(exc)) from exc
        return {"activity": activity}

    @app.post("/api/command")
    async def post_command(body: CommandBody) -> dict:
        command = body.command.strip()
        if not _valid_command(command):
            raise HTTPException(
                status_code=400,
                detail=(
                    "command must be TARE or start with PRED:, BEACON:, TIME:, "
                    "CAL:, SCALE: or COLLAR: and include an argument"
                ),
            )
        try:
            await pipeline().send_command(command)
        except RuntimeError as exc:
            raise HTTPException(status_code=409, detail=str(exc)) from exc
        return {"sent": command}

    # -- recordings ----------------------------------------------------
    @app.get("/api/sessions")
    def list_sessions() -> dict:
        return {
            "directory": str(resolved.sessions_dir) if resolved.sessions_dir else None,
            "sessions": sessions.list(active_session()),
        }

    @app.get("/api/sessions/{name}")
    def get_session(name: str) -> dict:
        try:
            return sessions.get(name, active_session())
        except SessionNameError as exc:
            raise HTTPException(status_code=400, detail=str(exc)) from exc
        except SessionNotFound as exc:
            raise HTTPException(status_code=404, detail=str(exc)) from exc

    @app.get("/api/sessions/{name}/records")
    def session_records(name: str, kind: str | None = None, offset: int = 0,
                        limit: int = 1000) -> dict:
        try:
            return sessions.records(name, kind=kind, offset=offset, limit=limit)
        except SessionNameError as exc:
            raise HTTPException(status_code=400, detail=str(exc)) from exc
        except SessionNotFound as exc:
            raise HTTPException(status_code=404, detail=str(exc)) from exc

    @app.get("/api/sessions/{name}/download")
    def download_session(name: str) -> FileResponse:
        try:
            path = sessions.download(name)
        except SessionNameError as exc:
            raise HTTPException(status_code=400, detail=str(exc)) from exc
        except SessionNotFound as exc:
            raise HTTPException(status_code=404, detail=str(exc)) from exc
        return FileResponse(path, media_type="application/x-ndjson",
                            filename=path.name)

    # -- live stream ---------------------------------------------------
    async def send_events(websocket: WebSocket, sub: Subscriber,
                          status_interval: float) -> None:
        while True:
            try:
                if status_interval > 0:
                    event = await asyncio.wait_for(
                        sub.queue.get(), timeout=status_interval
                    )
                else:
                    event = await sub.queue.get()
            except asyncio.TimeoutError:
                await websocket.send_json(
                    {"v": 1, "type": "status", "ts": time.time(),
                     "status": pipeline().live()}
                )
                continue
            await websocket.send_json(event)

    @app.websocket("/ws/live")
    async def live_stream(websocket: WebSocket) -> None:
        await websocket.accept()
        params = websocket.query_params
        kinds = [item.strip() for item in params.get("kinds", "").split(",") if item.strip()]
        since = _query_int(params.get("since"))
        replay = _query_int(params.get("replay"))
        status_interval = max(0.0, min(60.0, _query_float(
            params.get("status_interval"), 0.0
        )))
        sub_id, sub, backfill = pipeline().subscribe(
            kinds or None, since=since, replay=replay
        )
        sender: asyncio.Task | None = None
        try:
            await websocket.send_json(
                {
                    "v": 1,
                    "type": "hello",
                    "ts": time.time(),
                    "service": "human-demo-api",
                    "contract": "1.0",
                    "status": pipeline().live(),
                    "history": {
                        "from": backfill[0]["id"] if backfill else None,
                        "to": backfill[-1]["id"] if backfill else None,
                        "count": len(backfill),
                    },
                }
            )
            for event in backfill:
                await websocket.send_json(event)
            sender = asyncio.create_task(send_events(websocket, sub, status_interval))
            while True:
                message = await websocket.receive_json()
                if not isinstance(message, dict):
                    continue
                message_type = message.get("type")
                if message_type == "ping":
                    await websocket.send_json(
                        {"v": 1, "type": "pong", "ts": time.time()}
                    )
                elif message_type == "subscribe":
                    new_kinds = message.get("kinds")
                    pipeline().update_subscription(
                        sub_id,
                        [str(item) for item in new_kinds
                         if isinstance(item, str) and item]
                        if isinstance(new_kinds, list)
                        else None,
                    )
        except WebSocketDisconnect:
            pass
        except (TypeError, ValueError):
            with contextlib.suppress(Exception):
                await websocket.close(code=1003)
        finally:
            if sender is not None:
                sender.cancel()
                with contextlib.suppress(asyncio.CancelledError):
                    await sender
            pipeline().unsubscribe(sub_id)

    if WEB_DIR.is_dir():
        app.mount("/", StaticFiles(directory=str(WEB_DIR), html=True), name="web")

    return app


app = create_app()
