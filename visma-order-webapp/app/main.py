"""Webbapp för att skapa och ändra ordrar i Visma Administration 2000."""
from __future__ import annotations

import os
import secrets
from contextlib import asynccontextmanager
from pathlib import Path

from fastapi import Depends, FastAPI, HTTPException, Request
from fastapi.responses import FileResponse, JSONResponse
from fastapi.security import HTTPBasic, HTTPBasicCredentials
from fastapi.staticfiles import StaticFiles

from app.backends.base import BackendError, NotFoundError, OrderBackend
from app.models import Article, Customer, Order, OrderIn, OrderSummary

STATIC = Path(__file__).parent / "static"


def backend_from_env() -> OrderBackend:
    kind = os.environ.get("ORDER_BACKEND", "mock").lower()
    if kind == "adk":
        from app.backends.adk import AdkBackend
        return AdkBackend(
            dll_path=os.environ["ADK_DLL_PATH"],
            system_path=os.environ["ADK_SYSTEM_PATH"],
            company_path=os.environ["ADK_COMPANY_PATH"],
        )
    from app.backends.mock import MockBackend
    return MockBackend(os.environ.get("MOCK_DATA_FILE", "mock-data.json"))


def create_app(backend: OrderBackend | None = None) -> FastAPI:
    @asynccontextmanager
    async def lifespan(app: FastAPI):
        app.state.backend = backend or backend_from_env()
        yield
        app.state.backend.close()

    security = HTTPBasic(auto_error=False)
    user, password = os.environ.get("APP_USERNAME"), os.environ.get("APP_PASSWORD")

    def auth(creds: HTTPBasicCredentials | None = Depends(security)) -> None:
        if not (user and password):
            return
        if not creds or not (secrets.compare_digest(creds.username, user)
                             and secrets.compare_digest(creds.password, password)):
            raise HTTPException(401, "Inloggning krävs", headers={"WWW-Authenticate": "Basic"})

    app = FastAPI(title="Visma orderhantering", lifespan=lifespan, dependencies=[Depends(auth)])

    @app.exception_handler(NotFoundError)
    async def _not_found(_: Request, e: NotFoundError):
        return JSONResponse({"detail": str(e)}, status_code=404)

    @app.exception_handler(BackendError)
    async def _backend_error(_: Request, e: BackendError):
        return JSONResponse({"detail": str(e)}, status_code=422)

    def be(request: Request) -> OrderBackend:
        return request.app.state.backend

    # Vanliga (sync) funktioner: FastAPI kör dem i en trådpool, så ADK-anrop blockerar inte servern.
    @app.get("/api/orders", response_model=list[OrderSummary])
    def list_orders(request: Request, q: str = "", limit: int = 100):
        return be(request).list_orders(q, limit)

    @app.get("/api/orders/{number}", response_model=Order)
    def get_order(request: Request, number: str):
        return be(request).get_order(number)

    @app.post("/api/orders", response_model=Order, status_code=201)
    def create_order(request: Request, order: OrderIn):
        return be(request).create_order(order)

    @app.put("/api/orders/{number}", response_model=Order)
    def update_order(request: Request, number: str, order: OrderIn):
        return be(request).update_order(number, order)

    @app.get("/api/customers", response_model=list[Customer])
    def customers(request: Request, q: str = ""):
        return be(request).list_customers(q)

    @app.get("/api/articles", response_model=list[Article])
    def articles(request: Request, q: str = ""):
        return be(request).list_articles(q)

    @app.get("/", include_in_schema=False)
    def index():
        return FileResponse(STATIC / "index.html")

    app.mount("/static", StaticFiles(directory=STATIC), name="static")
    return app


app = create_app()
