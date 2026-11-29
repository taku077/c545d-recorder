"""Deterministic parser fixtures, independent of GStreamer or a real camera."""
import contextlib
import io
import unittest
from check_c545d_audio_rtp_trace_ci import audit

def fixture():
    source=[];receiver=[]
    for i in range(6):
        t=i*40000000
        rt=(0xffffff00+i*320)%(1<<32)
        seq=(65534+i)%65536
        marker=i//2
        source += [
            f"C545D_AUDIO_SOURCE_RAW,marker={marker},offset_ns={t},running={t}",
            f"C545D_AUDIO_SOURCE_PAY,track=2,ssrc=42,seq={seq},rtp={rt},running={t},pts={t}",
        ]
        for stage,g in (("jitter_in","j0"),("jitter_out","j0"),("depay_in","d0")):
            ts=t+(i*100000 if stage=="jitter_in" else i*200000)
            receiver.append(f"C545D_AUDIO_RTP_PACKET,stage={stage},group={g},ssrc=42,seq={seq},rtp={rt},pts={ts},dts={ts},running={ts},offset=0")
        p=t+i*200000
        receiver += [
            f"C545D_AUDIO_RTP_MEDIA,group=d0,pts={p},running={p},duration=40000000",
            f"C545D_AUDIO_TRACE,stage=pcma_out,running_ns={p},pts_ns={p},rate=8000,samples=320,above=10,first=2,last=11",
        ]
    for i in (0,1):
        ext=0xffffff00+i*8000
        receiver += [
            f"C545D_RTSP_SR_WIRE,group=j0,ssrc=42,rtp={ext%(1<<32)},ntp={(100+i)<<32}",
            f"C545D_RTSP_SR_SYNC,group=j0,valid=1,ssrc=42,rate=8000,sr={ext},ntp={(100+i)*1000000000},base={0xffffff00},base_ns={i*1000},offset=0",
        ]
    return source,receiver

def run(s,r,min_packets=6):
    result=io.StringIO()
    with contextlib.redirect_stdout(result):
        audit("\n".join(s),"\n".join(r),min_packets=min_packets)
    return result.getvalue()

class AudioRtpAudit(unittest.TestCase):
    def test_wrap_and_known_errors(self):
        s,r=fixture()
        out=run(s,r)
        self.assertIn("C545D_AUDIO_RTP_CAPTURE,pay=6,joined=6,wire=2,matched_reports=2,markers=3,qualification_not_implied=1",out)
        self.assertIn("index=2,source_offset_ns=160000000,source_interval_ns=160000000,rtp_error_ns=0,input_error_ns=400000,jitter_error_ns=800000,pcma_error_ns=800000,pcm_onset_ns=250000",out)
        self.assertIn("index=1,sender_delta_ns=0,base_delta_ns=1000,offset_ns=0",out)

    def test_missing_packet(self):
        s,r=fixture()
        r=[x for x in r if not ("stage=jitter_out" in x and "seq=65534," in x)]
        with self.assertRaisesRegex(ValueError,"^join$"):run(s,r)

    def test_missing_first_marker_with_enough_packets(self):
        s,r=fixture()
        r=[x for x in r if not ("stage=jitter_out" in x and "seq=65534," in x)]
        with self.assertRaisesRegex(ValueError,"^marker_join$"):run(s,r,5)

    def test_duplicate_identity(self):
        s,r=fixture()
        with self.assertRaisesRegex(ValueError,"^duplicate$"):run(s,r+[r[0]])

    def test_wrong_pcm_timestamp(self):
        s,r=fixture()
        r=[x.replace("pts_ns=80400000","pts_ns=80400001") for x in r]
        with self.assertRaisesRegex(ValueError,"^join$"):run(s,r)

    def test_wrong_clock_rate(self):
        s,r=fixture()
        r=[x.replace("rate=8000,sr=","rate=90000,sr=") for x in r]
        with self.assertRaisesRegex(ValueError,"^sr$"):run(s,r)

    def test_silent_marker(self):
        s,r=fixture()
        r=[x.replace("above=10","above=0") for x in r]
        with self.assertRaisesRegex(ValueError,"^pcm_marker$"):run(s,r)

if __name__=="__main__":
    unittest.main(verbosity=2)
