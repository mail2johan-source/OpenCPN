"""Fristående backend som sparar i en JSON-fil.

Används för utveckling och test utan Visma, och för att prova gränssnittet.
Beter sig som Visma i de delar appen bryr sig om: ordernummer tilldelas
löpande, kund och artiklar måste finnas, tomt pris/text hämtas från artikeln.
"""
from __future__ import annotations

import json
import threading
from datetime import date
from pathlib import Path

from app.backends.base import BackendError, NotFoundError, OrderBackend, matches
from app.models import Article, Customer, Order, OrderIn, OrderRow, OrderSummary

SEED = {
    "next_order_number": 1001,
    "customers": [
        {"number": "1", "name": "Andersson Bygg AB"},
        {"number": "2", "name": "Berglunds Café"},
        {"number": "3", "name": "Carlsson & Co HB"},
    ],
    "articles": [
        {"number": "A100", "name": "Skruv 4x40, 200 st", "price": 89.0},
        {"number": "A200", "name": "Plugg 6 mm, 100 st", "price": 49.0},
        {"number": "B300", "name": "Borrmaskin 18V", "price": 1495.0},
        {"number": "TIM", "name": "Arbetstimme", "price": 650.0},
    ],
    "orders": {},
}


class MockBackend(OrderBackend):
    def __init__(self, data_file: str | Path | None = None):
        self._path = Path(data_file) if data_file else None
        self._lock = threading.Lock()
        if self._path and self._path.exists():
            self._data = json.loads(self._path.read_text(encoding="utf-8"))
        else:
            self._data = json.loads(json.dumps(SEED))

    # --- intern hjälp -------------------------------------------------------
    def _save(self) -> None:
        if self._path:
            tmp = self._path.with_suffix(".tmp")
            tmp.write_text(json.dumps(self._data, ensure_ascii=False, indent=2), encoding="utf-8")
            tmp.replace(self._path)

    def _customer(self, number: str) -> dict:
        for c in self._data["customers"]:
            if c["number"] == number:
                return c
        raise BackendError(f"Kund {number} finns inte")

    def _article(self, number: str) -> dict:
        for a in self._data["articles"]:
            if a["number"] == number:
                return a
        raise BackendError(f"Artikel {number} finns inte")

    def _build(self, order_number: str, order: OrderIn) -> Order:
        customer = self._customer(order.customer_number)
        rows: list[OrderRow] = []
        for r in order.rows:
            r = r.model_copy()
            if r.article_number:
                art = self._article(r.article_number)
                r.description = r.description or art["name"]
                if r.unit_price is None:
                    r.unit_price = art["price"]
            rows.append(r)
        return Order(
            **order.model_dump(exclude={"rows", "order_date"}),
            order_date=order.order_date or date.today(),
            rows=rows,
            order_number=order_number,
            customer_name=customer["name"],
            total=round(sum(r.total for r in rows), 2),
        )

    # --- OrderBackend -------------------------------------------------------
    def list_orders(self, search: str = "", limit: int = 100) -> list[OrderSummary]:
        with self._lock:
            orders = [Order.model_validate(o) for o in self._data["orders"].values()]
        orders = [o for o in orders if matches(search, o.order_number, o.customer_number,
                                                o.customer_name, o.your_reference)]
        orders.sort(key=lambda o: int(o.order_number), reverse=True)
        return [OrderSummary(**o.model_dump(include=set(OrderSummary.model_fields))) for o in orders[:limit]]

    def get_order(self, order_number: str) -> Order:
        with self._lock:
            raw = self._data["orders"].get(order_number)
        if raw is None:
            raise NotFoundError(f"Order {order_number} finns inte")
        return Order.model_validate(raw)

    def create_order(self, order: OrderIn) -> Order:
        with self._lock:
            number = str(self._data["next_order_number"])
            result = self._build(number, order)
            self._data["next_order_number"] += 1
            self._data["orders"][number] = result.model_dump(mode="json")
            self._save()
            return result

    def update_order(self, order_number: str, order: OrderIn) -> Order:
        with self._lock:
            if order_number not in self._data["orders"]:
                raise NotFoundError(f"Order {order_number} finns inte")
            result = self._build(order_number, order)
            self._data["orders"][order_number] = result.model_dump(mode="json")
            self._save()
            return result

    def list_customers(self, search: str = "", limit: int = 50) -> list[Customer]:
        return [Customer(**c) for c in self._data["customers"] if matches(search, c["number"], c["name"])][:limit]

    def list_articles(self, search: str = "", limit: int = 50) -> list[Article]:
        return [Article(**a) for a in self._data["articles"] if matches(search, a["number"], a["name"])][:limit]
