from http.server import ThreadingHTTPServer, SimpleHTTPRequestHandler
from pathlib import Path
from urllib.parse import urlsplit
class Handler(SimpleHTTPRequestHandler):
    def __init__(self,*a,**kw):
        super().__init__(*a,directory=str(Path(__file__).parent),**kw)
    def do_GET(self):
        if urlsplit(self.path).path in ('/','/callback'):
            self.path='/room-usb.html'
        super().do_GET()
    def log_request(self,code='-',size='-'):
        self.log_message('%s %s %s',self.command,urlsplit(self.path).path,code)
if __name__=='__main__':
    print('Open http://127.0.0.1:8000/room-usb.html',flush=True)
    ThreadingHTTPServer(('127.0.0.1',8000),Handler).serve_forever()
