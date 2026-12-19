"""
A small XML-RPC server for psm.xmlrpc, on a free port of 127.0.0.1.

  python3 xmlrpc_server.py <port file>

It writes the port to the file and goes on in the background, until it is
called with the method test.shutdown, or for ten minutes.
"""
import base64, http.server, os, re, signal, sys, threading, time, xmlrpc.client


class Raw(bytes):
    """The whole body of a response"""


def response(value):
    return Raw(b'<?xml version="1.0"?><methodResponse><params><param><value>' +
               value.encode() + b'</value></param></params></methodResponse>')


def describe(value, body):
    """What came over the wire, beginning with the tag if it is a number"""
    tag = re.search(rb'<value><([^/>]+)', body)
    if isinstance(value, (int, float)):
        return tag.group(1).decode() + ' ' + str(value)
    if isinstance(value, xmlrpc.client.Binary):
        return 'base64 ' + value.data.hex()
    if isinstance(value, xmlrpc.client.DateTime):
        return 'dateTime ' + value.value
    if isinstance(value, str) and len(value) > 100:
        return 'str of %d, %s' % (len(value), value[-5:])
    return type(value).__name__ + ' ' + str(value)


def fail():
    raise xmlrpc.client.Fault(42, 'So long, and thanks for all the fish')


DATE = xmlrpc.client.DateTime('19791012T13:14:15')
BINARY = xmlrpc.client.Binary(b'\0\xff\x01')

VALUES = {
    'scalars': [3, 1, 2],
    'mixed': [1, 'two', 3.5, None, True],
    'numbers': [1, 2.5, None],
    'dates': [DATE, None],
    'binary': [BINARY, 'text'],
    'nulls': [None, None],
    'long': ['x' * 70000, 'short'],
    'rows': [{'id': 1, 'name': 'Arthur', 'born': DATE},
             {'name': 'Zaphod \xfc', 'id': 2, 'heads': 2},
             {'id': None, 'name': None, 'born': None}],
    'rows_mixed': [{'id': 1}, 2],
    'row': {'id': 42, 'pi': 3.25, 'yes': True, 'none': None, 'bin': xmlrpc.client.Binary(b'abc')},
    'columns': {'a': [1, 2, 3], 'b': ['x'], 'c': []},
    'some_arrays': {'a': [1, 2], 'b': 'x'},
    'nested': {'id': 1, 'list': [1, 2]},
    'nested_rows': [{'id': 1, 'more': {'x': 1}}, {'id': 2, 'more': 'text'}],
    'array_in_array': [[1, 2], [3, 4]],
    'empty_array': [],
    'empty_struct': {},
    'empty_name': [{'': 1}],
    'many': [{'n': n, 's': 'row %d' % n} for n in range(2000)],
    'i8': response('<array><data><value><i8>9007199254740993</i8></value>'
                   '<value><i8>-9223372036854775808</i8></value></data></array>'),
    'i8_one': response('<i8>9007199254740993</i8>'),
    'not_xml': Raw(b'Mostly harmless'),
    'cut': Raw(b'<?xml version="1.0"?><methodResponse><params>'),
    'large': 'x' * 3000000,
    'huge': 'x' * 5000000,
    'dolphin': ['\U0001f42c', 'a\tb\nc'],
    'wide': {'c%d' % n: n for n in range(5000)},
    'no_first': [{}, {'a': 1}, {'b': 2, 'a': 3}],
    'fraction': xmlrpc.client.DateTime('19791012T13:14:15.678901'),
    'fractions': [DATE, xmlrpc.client.DateTime('19791012T13:14:15.678901')],
    'bad_date': [DATE, xmlrpc.client.DateTime('19790231T00:00:00')],
}


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    stop = False

    def log_message(self, *args):
        pass

    def call(self, method, params):
        if method == 'test.describe':
            return describe(*params, self.body)
        if method == 'test.echo':
            return params[0]
        if method == 'test.count':
            return len(params)
        if method == 'test.get':
            return VALUES[params[0]]
        if method == 'test.i8':
            return response('<i8>%s</i8>' % params[0])
        if method == 'test.raw':
            return response(params[0])
        if method == 'test.document':
            return Raw(params[0].encode())
        if method == 'test.nested':
            # As values, and as elements which nobody knows
            n = params[0]
            return (response('<array><data><value>' * n + '1' +
                             '</value></data></array>' * n) if n > 0 else
                    Raw(b'<a>' * -n + b'</a>' * -n))
        if method == 'test.endless':
            self.endless()
        if method == 'test.sleep':
            time.sleep(params[0])
            return params[0]
        if method == 'test.path':
            return self.path
        if method == 'test.auth':
            auth = self.headers.get('Authorization', 'none')
            return base64.b64decode(auth[6:]).decode() if auth != 'none' else auth
        if method == 'test.shutdown':
            self.close_connection = self.stop = True
            return True
        if method == 'x' * 200:
            return 'a long name'
        return fail()

    def endless(self):
        self.send_response(200)
        self.send_header('Content-Type', 'text/xml')
        self.end_headers()
        self.close_connection = True
        try:
            # Not really, so that the test ends if nobody stops it
            for n in range(1000):
                self.wfile.write(b' ' * 100000)
        except OSError:
            pass
        sys.exit()

    def do_POST(self):
        self.body = body = self.rfile.read(int(self.headers['Content-Length']))
        if self.path in ('/moved', '/missing'):
            self.send_response(302 if self.path == '/moved' else 404)
            self.send_header('Location', '/RPC2')
            self.send_header('Content-Length', '0')
            self.end_headers()
            return
        try:
            params, method = xmlrpc.client.loads(body)
            result = self.call(method, params)
            if not isinstance(result, Raw):
                result = xmlrpc.client.dumps((result,), methodresponse=True,
                                             allow_none=True)
                # A parser takes a plain one for part of a line end
                result = result.replace('\r', '&#13;').encode()
        except xmlrpc.client.Fault as fault:
            result = xmlrpc.client.dumps(fault, methodresponse=True).encode()
        self.send_response(200)
        self.send_header('Content-Type', 'text/xml')
        self.send_header('Content-Length', str(len(result)))
        self.end_headers()
        try:
            self.wfile.write(result)
        except OSError:
            pass                        # the client was killed
        if self.stop:
            self.wfile.flush()
            threading.Thread(target=self.server.shutdown).start()


server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
server.daemon_threads = True
if os.fork():
    # The socket is listening already, nobody has to wait for the child
    with open(sys.argv[1], 'w') as f:
        f.write('let $xmlrpc_port= %d;\n' % server.server_address[1])
    os._exit(0)
os.setsid()
null = os.open(os.devnull, os.O_RDWR)
for fd in (0, 1, 2):
    os.dup2(null, fd)
signal.alarm(600)
server.serve_forever()
