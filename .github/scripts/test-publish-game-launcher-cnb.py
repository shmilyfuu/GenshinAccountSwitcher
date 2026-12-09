import importlib.util
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("publisher", Path(__file__).with_name("publish-game-launcher-cnb.py"))
publisher = importlib.util.module_from_spec(spec)
spec.loader.exec_module(publisher)


class PublisherTests(unittest.TestCase):
    def test_empty_assets(self):
        self.assertEqual(publisher.asset_names({"assets": None}), set())
        self.assertEqual(publisher.asset_names({}), set())
        self.assertEqual(publisher.asset_names({"assets": []}), set())

    def test_existing_assets(self):
        self.assertEqual(publisher.asset_names({"assets": [{"name": "file.zip"}]}), {"file.zip"})
        with self.assertRaises(RuntimeError):
            publisher.asset_names({"assets": "invalid"})

    def test_existing_release_with_null_assets(self):
        data = {"id": "123", "tag_name": "game-launcher-v0.3.6-test.1",
                "draft": False, "prerelease": True, "assets": None}
        with patch.object(publisher, "find_release", return_value=data), \
             patch.object(publisher, "api", return_value=data) as api, \
             patch.object(publisher, "resolve_target") as resolve:
            release = publisher.get_release(data["tag_name"], "test", True)
            self.assertEqual(publisher.asset_names(release), set())
            self.assertEqual(api.call_args.args[0], "GET")
            resolve.assert_not_called()

    def test_upload_then_confirmation_then_verify(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "file.sha256"
            path.write_text("checksum")
            events = []
            def api(method, url, **kwargs):
                events.append(kwargs["operation"])
                if kwargs["operation"] == "asset upload URL":
                    return {"upload_url": "https://api.cnb.cool/upload",
                            "verify_url": "https://api.cnb.cool/confirm",
                            "expires_in_sec": 10}
                self.assertEqual(kwargs["params"], {"ttl": 0})
            def curl(args, **kwargs):
                events.append("PUT")
                self.assertIn("PUT", args)
                self.assertIn("Authorization: Bearer test-token", args)
                return subprocess.CompletedProcess(args, 0, stdout="200 8 8 1", stderr="")
            def verify(*args):
                events.append("verify")
            with patch.object(publisher, "TOKEN", "test-token"), \
                 patch.object(publisher, "api", side_effect=api), \
                 patch.object(publisher.subprocess, "run", side_effect=curl), \
                 patch.object(publisher, "verify", side_effect=verify):
                publisher.upload({"id": "123"}, "test", path)
            self.assertEqual(events, ["asset upload URL", "PUT", "asset confirmation", "verify"])


    def test_channel_tags(self):
        self.assertEqual(publisher.channel_tag(False),"game-launcher")
        self.assertEqual(publisher.channel_tag(True),"game-launcher-test")

    def test_grouped_channel_retention(self):
        records=[{"tag_name":"game-launcher-"+v,"draft":False,"prerelease":"-test." in v}
                 for v in ["v0.3.6","v0.3.7","v0.3.8","v0.3.9","v0.3.9-test.1","v0.3.9-test.2","v0.3.9-test.9","v0.3.9-test.10"]]
        self.assertEqual({r["tag_name"] for r in publisher.keep_recent(records)},
                         {"game-launcher-"+v for v in ["v0.3.7","v0.3.8","v0.3.9","v0.3.9-test.2","v0.3.9-test.9","v0.3.9-test.10"]})
        self.assertEqual(publisher.grouped_name("game-launcher-v0.3.9-test.10","GameLauncher-Windows-x64.zip"),"GameLauncher-v0.3.9-test.10-Windows-x64.zip")


    def test_fps_grouped_name(self):
        self.assertEqual(publisher.grouped_name("game-launcher-v1.0.0","fps-worker.zip"),"fps-worker-v1.0.0.zip")
        self.assertEqual(publisher.grouped_name("game-launcher-v1.0.0-test.23","fps-worker.zip.sha256"),"fps-worker-v1.0.0-test.23.zip.sha256")

    def test_component_pair_grouping(self):
        tag="game-launcher-v1.0.0-test.23"
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)
            source={}
            remote={}
            for name in publisher.ALL_NAMES:
                path=root/("input-"+name)
                path.write_bytes(name.encode())
                source[name]=path
                remote[name]={"name":name,"digest":"sha256:"+publisher.sha(path),"size":path.stat().st_size}
            record={"tag_name":tag,"prerelease":True,"draft":False,"assets":list(remote.values())}
            with patch.object(publisher,"archived_assets",return_value=remote), \
                 patch.object(publisher,"release_detail",return_value={"assets":[]}), \
                 patch.object(publisher,"upload") as upload:
                grouped=publisher.group_record(record,{"id":"123"},root,source)
                self.assertEqual(upload.call_count,4)
                self.assertEqual({a["name"] for a in grouped["assets"]},{publisher.grouped_name(tag,n) for n in publisher.ALL_NAMES})
                record["assets"]=record["assets"][:-1]
                with self.assertRaises(RuntimeError):
                    publisher.group_record(record,{"id":"123"},root,source)

    def test_legacy_bridge_record(self):
        bridge_spec = importlib.util.spec_from_file_location("bridge", Path(__file__).with_name("restore-launcher-cnb-compatibility.py"))
        bridge = importlib.util.module_from_spec(bridge_spec)
        bridge_spec.loader.exec_module(bridge)
        remote = {name: {"name": name, "digest": "sha256:" + str(i)*64, "size": i+1}
                  for i, name in enumerate(publisher.NAMES)}
        record = {"tag_name": bridge.TAG, "download_tag": bridge.CHANNEL, "prerelease": True, "draft": False,
                  "assets": [{**asset, "name": publisher.grouped_name(bridge.TAG, name)}
                             for name, asset in remote.items()]}
        merged = bridge.compatible_record(record, remote)
        self.assertEqual(len(merged["assets"]), 4)
        self.assertEqual(bridge.compatible_record(merged, remote), merged)
        for name in publisher.NAMES:
            self.assertIn(remote[name], merged["assets"])
        with patch.object(publisher, "archived_assets", return_value=remote), \
             patch.object(publisher, "release_detail", return_value={"assets": []}), \
             patch.object(publisher, "public_download", side_effect=RuntimeError("stop")):
            # Retention uses the same unique tag for the two client formats.
            self.assertEqual(publisher.keep_recent([merged]), [merged])


if __name__ == "__main__":
    unittest.main()
