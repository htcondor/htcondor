# Testing HTTPS

You'll need a RabbitMQ broker with management enabled on some particular port.
If you're testing a specific one, skip to the **HTCondor** section below.

## RabbitMQ container

I tested with the Docker container `rabbitmq:4.0-management`.  I created a new
directory for this test.  The container needed a configuration file and
a self-signed certificate to do HTTPS.

I created the self-signed certificate (and corresponding CA):

```shell
openssl req -x509 -newkey rsa:2048 -days 365 -nodes -keyout ca_key.pem -out ca_cert.pem -subj "/CN=TestCa"
openssl req -newkey rsa:2048 -nodes -keyout server_key.pem -out server.csr -subj "/CN=localhost"
openssl x509 -req -in server.csr -CA ca_cert.pem -CAkey ca_key.pem -CAcreateserial -out server_cert.pem -days 365 -extfile <(printf "subjectAltName=DNS:localhost,IP:127.0.0.1")
```

I used the `rabbitmq.conf` file in this directory to enable SSL for HTTP and
AMQP.

I ran the container as follows:

```shell
docker run -d --name rabbitmq -p 15671:15671 -p 5671:5671 \
    -v "$(pwd)/rabbitmq.conf:/etc/rabbitmq/rabbitmq.conf:ro" \
    -v "$(pwd):/etc/rabbitmq/certs:ro" \
    rabbitmq:4.0-management
```

## HTCondor

I used the CHTC collector (`cm.chtc.wisc.edu`) as the source, and a personal
HTCondor I had lying around as the sink.  See `config.example` for the
test-specific knobs I used; if you're testing an existing broker, obviously
you'll need to change a bunch of the constants.

You'll need to download `libRabbitMQ.py` as well as `dashboard_source.http`
and `dashboard_sink.http`.

I ran the source in one window:

```shell
python3.11 ../source/src/amqp/dashboard_source.http
```

and the sink in another:

```shell
python3.11 ../../source/src/amqp/dashboard_sink.http
```

The exact Python version is unlikely to be important, but the `requests` module
must be installed.

You can watch what the source and sink are up to by looking at their logs:
`DashboardSourceLog` and `DashboardSinkLog` in the `LOG` directory of the
personal condor.  You can check the result by running `condor_status` against
your personal condor('s collector) and verifying that it includes entries from
CHTC.

# Testing AMQP

See the instructions in the commentary of `dashboard_sink.amqp` and
`dashboard_source.amqp`.
