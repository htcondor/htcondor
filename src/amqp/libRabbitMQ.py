import json
import urllib
import requests
import contextlib

from typing import Optional, Dict, Any

class RabbitMQHTTP:

    def __init__(self,
        host: str,
        username: str,
        password: str,
        vhost: str,
        routing_key: str,
        exchange: str,
    ):
        self.auth = (username, password)
        self.vhost = urllib.parse.quote(vhost, safe="")
        self.routing_key = routing_key
        self.exchange = exchange

        self.url        = f"https://{host}"
        self.send_url   = f"{self.url}/api/exchanges/{self.vhost}/{self.exchange}/publish"
        self.recv_url   = f"{self.url}/api/queues/{self.vhost}/{self.routing_key}/get"
        self.decl_url   = f"{self.url}/api/queues/{self.vhost}/{self.routing_key}"
        self.headers    = {"Content-Type": "application/json"}


    @contextlib.contextmanager
    def session(self,
        verify: str = None
    ) -> requests.Session:
        session = requests.Session()
        session.verify = verify
        session.headers = self.headers
        session.auth = self.auth

        adapter = requests.adapters.HTTPAdapter(
            pool_connections=1,
            pool_maxsize=1,
            pool_block=True,
        )
        session.mount("https://", adapter)

        yield session


    def declare_queue(self, session: requests.Session) -> requests.Response:
        payload = {
            "durable":      True,
            "arguments":    {},
            "auto_delete":  False,
        }

        response = session.put(
            self.decl_url,
            data=json.dumps(payload),
            timeout=30,
        )
        return response.ok, response


    def send_message(self,
        session: requests.Session,
        message: str,
        properties: Optional[Dict[str, Any]] = None
    ) -> tuple[bool, requests.Response]:
        payload = {
            "properties": properties or {},
            "routing_key": self.routing_key,
            "payload": message,
            "payload_encoding": "string",
        }

        routed = False
        response = session.post(
            self.send_url,
            data=json.dumps(payload),
            timeout=30,
        )

        try:
            blob = response.json()
            routed = blob["routed"]
        except requests.exceptions.JSONDecodeError:
            pass

        return routed, response


    def get_messages(
        self,
        session: requests.Session
    ) -> tuple[bool, requests.Response]:
        payload = {
            "count":    1024,
            "ackmode":  "ack_requeue_false",
            "encoding": "auto",
        }

        response = session.post(
            self.recv_url,
            data=json.dumps(payload),
            timeout=30,
        )
        return response.ok, response
