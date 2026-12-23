# A router for online_test: answers the search on UDP argv[1], describes itself and takes commands; the first port asked for is taken, and it only takes mappings without an end
import socket, sys, threading, http.server
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def say(self, code, t):
        t = t.encode(); self.send_response(code); self.send_header('Content-Length', str(len(t))); self.end_headers(); self.wfile.write(t)
    def do_GET(self):
        self.say(200, '<root><service><serviceType>urn:schemas-upnp-org:service:Layer3Forwarding:1</serviceType><controlURL>/no</controlURL></service>'
                      '<service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType><controlURL>/ctl/IP</controlURL></service></root>')
    def do_POST(self):
        b = self.rfile.read(int(self.headers['Content-Length'])).decode(); a = self.headers['SOAPAction']
        if self.path != '/ctl/IP': return self.say(404, '')
        if 'GetExternal' in a: return self.say(200, '<NewExternalIPAddress>203.0.113.9</NewExternalIPAddress>')
        if 'AddPort' in a:
            if '<NewExternalPort>24002<' in b: return self.say(500, '<errorCode>718</errorCode>')
            if '<NewLeaseDuration>0<' not in b: return self.say(500, '<errorCode>725</errorCode>')
            assert '<NewInternalPort>24002<' in b and '<NewInternalClient>10.0.0.5<' in b
        self.say(200, '<ok/>')
w = http.server.HTTPServer(('127.0.0.1', 0), H); threading.Thread(target=w.serve_forever, daemon=True).start()
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(('127.0.0.1', int(sys.argv[1]))); s.settimeout(20)
try:
    while True:
        d, a = s.recvfrom(2000)
        s.sendto(('HTTP/1.1 200 OK\r\nST: x\r\nLOCATION: http://127.0.0.1:%d/d.xml\r\n\r\n' % w.server_port).encode(), a)
except socket.timeout: pass
