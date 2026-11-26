"""FastAPI entry point for the Human Demo pipeline (DATA-03 Part A)."""

from __future__ import annotations

from contextlib import asynccontextmanager

from fastapi import FastAPI, HTTPException
from fastapi.middleware.cors import CORSMiddleware
from pydantic import BaseModel, Field

from .live import LivePipeline, Settings

ALLOWED_COMMANDS = ("PRED:", "BEACON:", "TIME:", "TARE", "CAL:", "SCALE:", "COLLAR:")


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
        version="0.1.0",
        description=(
            "DATA-03 Part A: TCP ingestion from the collar bridge, latest "
            "telemetry, external activity results and command passthrough. "
            "The judge UI contract (including any WebSocket) is pending."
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

    @app.get("/api/health")
    def health() -> dict:
        return {"status": "ok", "service": "human-demo-api"}

    @app.get("/api/status")
    def status() -> dict:
        return pipeline().status()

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
        if not command.startswith(ALLOWED_COMMANDS):
            raise HTTPException(
                status_code=400,
                detail=(
                    "command must start with PRED:, BEACON:, TIME:, TARE, "
                    "CAL:, SCALE: or COLLAR:"
                ),
            )
        try:
            await pipeline().send_command(command)
        except RuntimeError as exc:
            raise HTTPException(status_code=409, detail=str(exc)) from exc
        return {"sent": command}

    return app


app = create_app()
