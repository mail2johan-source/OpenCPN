"""Backend mot Visma Administration 2000 via Visma ADK.

Kräver Windows, en installerad Visma Administration med ADK (integrations-
licens) och paketet pythonnet. Appen pratar med ADK:s .NET-wrapper
(AdkNetWrapper.dll) som i sin tur anropar Adk.dll.

ADK är inte trådsäkert, därför går alla anrop genom ett lås och servern ska
köras med en enda worker.
"""
from __future__ import annotations

import threading
from contextlib import contextmanager
from datetime import date
from typing import Any, Iterator, Optional

from app.backends import adk_fields as F
from app.backends.base import BackendError, NotFoundError, OrderBackend, matches
from app.models import Article, Customer, Order, OrderIn, OrderRow, OrderSummary


def _first(res: Any) -> Any:
    """pythonnet returnerar (returvärde, ref-param, ...) för metoder med ref-parametrar."""
    return res[0] if isinstance(res, tuple) else res


def _last(res: Any) -> Any:
    return res[-1] if isinstance(res, tuple) else res


class AdkBackend(OrderBackend):
    def __init__(self, dll_path: str, system_path: str, company_path: str):
        try:
            import clr  # pythonnet
        except ImportError as e:  # pragma: no cover - bara på Windows
            raise BackendError("pythonnet saknas: pip install pythonnet") from e
        clr.AddReference(dll_path)
        from AdkNetWrapper import Api  # type: ignore  # noqa: E402

        self.api = Api
        self._lock = threading.RLock()
        self._check_field_names()
        self._check(self.api.AdkOpen(system_path, company_path))

    # --- låg nivå -----------------------------------------------------------
    def _id(self, name: str) -> Any:
        return getattr(self.api, name)

    def _check_field_names(self) -> None:
        missing = [v for k, v in vars(F).items() if k.isupper() and not hasattr(self.api, v)]
        if missing:
            raise BackendError("Okända ADK-namn, justera app/backends/adk_fields.py: " + ", ".join(missing))

    def _ok(self, err: Any) -> bool:
        return _first(err).lRc == self.api.ADKE_OK

    def _check(self, res: Any) -> None:
        err = _first(res)
        if err.lRc != self.api.ADKE_OK:
            msg = _last(self.api.AdkGetErrorText(err, self.api.ADK_ERROR_TEXT_TYPE.elRc, "", 256))
            raise BackendError(f"Visma ADK: {msg}")

    @contextmanager
    def _data(self, table: str) -> Iterator[int]:
        p = self.api.AdkCreateData(self._id(table))
        try:
            yield p
        finally:
            self.api.AdkDeleteStruct(p)

    def _get_str(self, p: int, field: str) -> str:
        return (_last(self.api.AdkGetStr(p, self._id(field), "")) or "").strip()

    def _set_str(self, p: int, field: str, value: str) -> None:
        self._check(self.api.AdkSetStr(p, self._id(field), value))

    def _get_num(self, p: int, field: str) -> float:
        return float(_last(self.api.AdkGetDouble(p, self._id(field), 0.0)))

    def _set_num(self, p: int, field: str, value: float) -> None:
        self._check(self.api.AdkSetDouble(p, self._id(field), float(value)))

    # ADK lagrar datum som heltal ÅÅÅÅMMDD.
    def _get_date(self, p: int, field: str) -> Optional[date]:
        v = int(_last(self.api.AdkGetDate(p, self._id(field), 0)))
        return date(v // 10000, v // 100 % 100, v % 100) if v else None

    def _set_date(self, p: int, field: str, value: Optional[date]) -> None:
        if value:
            self._check(self.api.AdkSetDate(p, self._id(field), value.year * 10000 + value.month * 100 + value.day))

    def _iterate(self, p: int) -> Iterator[None]:
        if not self._ok(self.api.AdkFirst(p)):
            return
        while True:
            yield
            if not self._ok(self.api.AdkNext(p)):
                return

    # --- översättning ADK <-> modeller --------------------------------------
    def _find_head(self, p: int, order_number: str) -> None:
        self._set_str(p, F.HEAD_NUMBER, order_number)
        if not self._ok(self.api.AdkFind(p)):
            raise NotFoundError(f"Order {order_number} finns inte")

    def _read_order(self, p: int) -> Order:
        rows: list[OrderRow] = []
        n = int(self._get_num(p, F.HEAD_NROWS))
        if n:
            prows = _last(self.api.AdkGetData(p, self._id(F.HEAD_ROWS), 0))
            for i in range(n):
                r = _last(self.api.AdkGetDataRow(prows, i))
                rows.append(OrderRow.model_construct(
                    article_number=self._get_str(r, F.ROW_ARTICLE_NUMBER),
                    description=self._get_str(r, F.ROW_TEXT),
                    quantity=self._get_num(r, F.ROW_QUANTITY),
                    unit_price=self._get_num(r, F.ROW_PRICE),
                ))
        return Order.model_construct(
            order_number=self._get_str(p, F.HEAD_NUMBER),
            customer_number=self._get_str(p, F.HEAD_CUSTOMER_NUMBER),
            customer_name=self._get_str(p, F.HEAD_CUSTOMER_NAME),
            order_date=self._get_date(p, F.HEAD_ORDER_DATE),
            delivery_date=self._get_date(p, F.HEAD_DELIVERY_DATE),
            your_reference=self._get_str(p, F.HEAD_YOUR_REFERENCE),
            our_reference=self._get_str(p, F.HEAD_OUR_REFERENCE),
            total=self._get_num(p, F.HEAD_TOTAL),
            rows=rows,
        )

    def _write_order(self, p: int, order: OrderIn) -> None:
        self._set_str(p, F.HEAD_CUSTOMER_NUMBER, order.customer_number)
        self._set_date(p, F.HEAD_ORDER_DATE, order.order_date)
        self._set_date(p, F.HEAD_DELIVERY_DATE, order.delivery_date)
        self._set_str(p, F.HEAD_YOUR_REFERENCE, order.your_reference)
        self._set_str(p, F.HEAD_OUR_REFERENCE, order.our_reference)

        prows = self.api.AdkCreateDataRow(self._id(F.DB_ORDER_ROW), len(order.rows))
        for i, row in enumerate(order.rows):
            r = _last(self.api.AdkGetDataRow(prows, i))
            if row.article_number:
                # Sätts först så att Visma fyller i text/pris från artikeln.
                self._set_str(r, F.ROW_ARTICLE_NUMBER, row.article_number)
                self._set_num(r, F.ROW_QUANTITY, row.quantity)
            if row.description:
                self._set_str(r, F.ROW_TEXT, row.description)
            if row.unit_price is not None:
                self._set_num(r, F.ROW_PRICE, row.unit_price)
        self._set_num(p, F.HEAD_NROWS, len(order.rows))
        self._check(self.api.AdkSetData(p, self._id(F.HEAD_ROWS), prows))

    # --- OrderBackend -------------------------------------------------------
    def list_orders(self, search: str = "", limit: int = 100) -> list[OrderSummary]:
        out: list[OrderSummary] = []
        with self._lock, self._data(F.DB_ORDER_HEAD) as p:
            for _ in self._iterate(p):
                s = OrderSummary(
                    order_number=self._get_str(p, F.HEAD_NUMBER),
                    customer_number=self._get_str(p, F.HEAD_CUSTOMER_NUMBER),
                    customer_name=self._get_str(p, F.HEAD_CUSTOMER_NAME),
                    order_date=self._get_date(p, F.HEAD_ORDER_DATE),
                    total=self._get_num(p, F.HEAD_TOTAL),
                )
                if matches(search, s.order_number, s.customer_number, s.customer_name):
                    out.append(s)
        out.sort(key=lambda s: (s.order_date or date.min, s.order_number), reverse=True)
        return out[:limit]

    def get_order(self, order_number: str) -> Order:
        with self._lock, self._data(F.DB_ORDER_HEAD) as p:
            self._find_head(p, order_number)
            return self._read_order(p)

    def create_order(self, order: OrderIn) -> Order:
        with self._lock, self._data(F.DB_ORDER_HEAD) as p:
            self._write_order(p, order)
            self._check(self.api.AdkAdd(p))
            number = self._get_str(p, F.HEAD_NUMBER)
        return self.get_order(number)

    def update_order(self, order_number: str, order: OrderIn) -> Order:
        with self._lock, self._data(F.DB_ORDER_HEAD) as p:
            self._find_head(p, order_number)
            self._write_order(p, order)
            self._check(self.api.AdkUpdate(p))
        return self.get_order(order_number)

    def list_customers(self, search: str = "", limit: int = 50) -> list[Customer]:
        out: list[Customer] = []
        with self._lock, self._data(F.DB_CUSTOMER) as p:
            for _ in self._iterate(p):
                c = Customer(number=self._get_str(p, F.CUSTOMER_NUMBER), name=self._get_str(p, F.CUSTOMER_NAME))
                if matches(search, c.number, c.name):
                    out.append(c)
                    if len(out) >= limit:
                        break
        return out

    def list_articles(self, search: str = "", limit: int = 50) -> list[Article]:
        out: list[Article] = []
        with self._lock, self._data(F.DB_ARTICLE) as p:
            for _ in self._iterate(p):
                a = Article(number=self._get_str(p, F.ARTICLE_NUMBER), name=self._get_str(p, F.ARTICLE_NAME))
                if matches(search, a.number, a.name):
                    out.append(a)
                    if len(out) >= limit:
                        break
        return out

    def close(self) -> None:
        with self._lock:
            self.api.AdkClose()
