"""Gemensamt gränssnitt för var ordrarna faktiskt lagras."""
from __future__ import annotations

from abc import ABC, abstractmethod

from app.models import Article, Customer, Order, OrderIn, OrderSummary


class BackendError(Exception):
    """Fel från Visma/lagringen som ska visas för användaren."""


class NotFoundError(BackendError):
    pass


class OrderBackend(ABC):
    @abstractmethod
    def list_orders(self, search: str = "", limit: int = 100) -> list[OrderSummary]: ...

    @abstractmethod
    def get_order(self, order_number: str) -> Order: ...

    @abstractmethod
    def create_order(self, order: OrderIn) -> Order: ...

    @abstractmethod
    def update_order(self, order_number: str, order: OrderIn) -> Order: ...

    @abstractmethod
    def list_customers(self, search: str = "", limit: int = 50) -> list[Customer]: ...

    @abstractmethod
    def list_articles(self, search: str = "", limit: int = 50) -> list[Article]: ...

    def close(self) -> None:
        pass


def matches(search: str, *values: str) -> bool:
    s = search.strip().lower()
    return not s or any(s in (v or "").lower() for v in values)
