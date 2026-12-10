"""No-network regression checks for owner-only Music and credential renewal."""
import http.client
import json
from pathlib import Path
import sys
import tempfile
import threading
import unittest
from unittest.mock import Mock, patch
from http.server import HTTPServer

ROOT=Path(__file__).resolve().parents[1]
sys.path[:0]=[str(ROOT/"server"),str(ROOT/"src")]
from owner_access import OwnerStore, PolicyError, new_owner
from music_household import issue, _record_name
from tailnet_enrollment import make_handler, MUSIC_ROUTE
import music_device_client as client
from music_rest import MusicAuthorizationError, MusicRESTError

OWNER="1042"
NODE=(OWNER,"node-one")
HOST="100.121.156.34"
URL="http://"+HOST+":8688"
APP="test-app-credential-000"
REST="test-rest-credential-000"


class FakeAPI:
    def __init__(self):
        self.app=0
        self.session=0
        self.revoked=[]
    def login(self,*args):
        return "master-never-returned","music-user"
    def create_app(self,*args):
        self.app+=1
        return APP,"app-"+str(self.app)
    def create_companion(self,*args):
        self.session+=1
        return REST,"session-"+str(self.session)
    def revoke(self,token,*,app_id=None,session_id=None):
        self.revoked.append((app_id,session_id))


class HouseholdMusicTests(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.state=str(Path(self.tmp.name)/"owner")
        self.store=OwnerStore(self.state)
        self.policy=new_owner("user",{"success":True,"profiles":[
            {"id":"user","apps":[{"title":"Steam"}]}]})
        with self.store.locked() as fd:
            self.store.write(fd,self.policy)
        self.account={"owner_principal_id":self.policy["principals"][0]["id"],
                      "base_url":"http://127.0.0.1:8688",
                      "username":"owner","password":"not-returned"}
        self.api=FakeAPI()

    def provision(self,mode,node=NODE,url=URL,**kw):
        return issue(self.state,node,{"version":1,"mode":mode,"music_url":url},
                     account_reader=lambda:self.account,api_factory=lambda _:self.api,
                     host_address=lambda:HOST,**kw)

    def test_no_wolf_device_required_and_discover_preserves_playback(self):
        self.assertEqual(self.policy["devices"],[])
        self.assertEqual(self.provision("full")["credentials"],
                         {"app_password":APP,"rest_token":REST})
        self.assertEqual(self.provision("discover")["credentials"],
                         {"rest_token":REST})
        self.assertEqual(self.api.app,1)
        self.assertEqual(self.api.revoked,[(None,"session-1")])
        record=Path(self.state)/_record_name(NODE)
        self.assertEqual(record.stat().st_mode&0o777,0o600)
        saved=json.loads(record.read_text())
        self.assertEqual(saved["app_password_id"],"app-1")
        self.assertEqual(saved["companion_session_id"],"session-2")
        self.assertNotIn(APP,record.read_text())
        self.assertNotIn(REST,record.read_text())
        with self.store.locked() as fd:
            self.assertEqual(self.store.read(fd),self.policy)

    def test_per_node_isolation_and_local_access(self):
        self.provision("full")
        self.provision("full",(OWNER,"node-two"))
        self.provision("full",("local","1000"),url="http://127.0.0.1:8688",local=True)
        self.assertEqual(self.api.revoked,[])
        self.assertEqual(self.api.app,3)

    def test_url_mismatch_denied_before_provider(self):
        for url in ("http://100.80.10.1:8688","http://127.0.0.1:8688",
                    "http://"+HOST+":9000","https://example.org"):
            with self.subTest(url=url),self.assertRaises(PolicyError):
                self.provision("full",url=url)
        self.assertEqual(self.api.app,0)

    def test_account_mismatch_denied(self):
        self.account["owner_principal_id"]="unrelated"
        with self.assertRaises(PolicyError):
            self.provision("full")
        self.assertEqual(self.api.app,0)


class BrokerTests(unittest.TestCase):
    def post(self,enabled,identity,*,origin=None):
        mint=Mock(return_value={"success":True,"service":"music",
                                "credentials":{"rest_token":REST}})
        server=HTTPServer(("127.0.0.1",0),make_handler(
            OWNER,"/fake",verify=lambda *args:identity,
            owner_music_enabled=enabled,music_issue=mint))
        thread=threading.Thread(target=server.serve_forever,
                                kwargs={"poll_interval":0.01},daemon=True)
        thread.start()
        try:
            conn=http.client.HTTPConnection("127.0.0.1",server.server_port,timeout=2)
            headers={"Content-Type":"application/json"}
            if origin: headers["Origin"]=origin
            conn.request("POST",MUSIC_ROUTE,body=json.dumps(
                {"version":1,"mode":"discover","music_url":URL}),headers=headers)
            response=conn.getresponse()
            result=(response.status,json.loads(response.read()))
            conn.close()
        finally:
            server.shutdown()
            server.server_close()
            thread.join(timeout=2)
        return result,mint

    def test_explicit_opt_in_and_pinned_identity(self):
        for enabled,identity,origin in ((False,NODE,None),(True,None,None),
            (True,("9999","guest"),None),(True,NODE,"https://untrusted.example")):
            result,mint=self.post(enabled,identity,origin=origin)
            self.assertEqual(result[0],403)
            mint.assert_not_called()
        result,mint=self.post(True,NODE)
        self.assertEqual(result[0],200)
        mint.assert_called_once_with("/fake",NODE,
            {"version":1,"mode":"discover","music_url":URL})


class ClientRenewTests(unittest.TestCase):
    def test_missing_rest_renews_without_touching_app(self):
        acquire=Mock(return_value={"rest_token":REST})
        with patch.object(client,"rest_secret_api"),patch.object(client,"get_session",
             side_effect=MusicAuthorizationError("missing")),patch.object(client,"save_session") as save,patch.object(client,"vault") as vault:
            self.assertEqual(client.enroll_household(HOST,"owner",URL,
                discover_only=True,acquire=acquire),"connected")
        acquire.assert_called_once_with(HOST,"owner",URL,"discover")
        save.assert_called_once_with(URL,REST)
        vault.assert_not_called()

    def test_valid_token_or_network_failure_never_rotates(self):
        for error in (None,MusicRESTError("offline")):
            acquire=Mock()
            with patch.object(client,"rest_secret_api"),patch.object(client,"get_session",
                  return_value=REST),patch.object(client,"rest_request",side_effect=error):
                if error is None:
                    self.assertEqual(client.enroll_household(HOST,"owner",URL,
                        discover_only=True,acquire=acquire),"connected")
                else:
                    with self.assertRaises(MusicRESTError):
                        client.enroll_household(HOST,"owner",URL,discover_only=True,acquire=acquire)
            acquire.assert_not_called()

    def test_peer_must_match_local_owner(self):
        state={"BackendState":"Running","Self":{"UserID":1042,
            "TailscaleIPs":["100.85.2.8"]},"Peer":{"x":{"UserID":1042,
            "TailscaleIPs":[HOST]}}}
        runner=lambda *a,**k:Mock(stdout=json.dumps(state))
        self.assertEqual(client._tailnet_peer(HOST,runner=runner),"100.85.2.8")
        state["Peer"]["x"]["UserID"]=9999
        with self.assertRaises(client.HouseholdUnavailable):
            client._tailnet_peer(HOST,runner=runner)


if __name__=="__main__":
    unittest.main()
