"""A client may reproduce these baseline checks without credentials or network."""
import json
import os
from pathlib import Path

from action_ws import Codec, COMMAND, SUBSCRIBE, ACK, PROTO, WINDOW
from lab import pin, delay

root = Path(__file__).resolve().parent
settings = json.loads((root/'worker.example.json').read_text())
vectors = json.loads((root/'vectors.json').read_text())
assert settings['enabled'] is False and settings['parent']=='https://cc.example.invalid'
assert settings['externalSubprotocol']==PROTO and settings['maxUnackedEvents']==WINDOW
assert settings['maxMessageBytes']==4096
assert [settings[k] for k in ('pair','wss','poll','ack')]==['/pair','/link','/poll','/ack']
for active,field in [(True,'activeSeconds'),(False,'idleSeconds')]:
    assert abs(delay(active)/settings[field]-1)<0.101
assert delay(True,9,120)>=120
msg = vectors['delivery']
assert msg==dict(pin(msg),runId=msg['runId'],idem=msg['runId'],seq=1)
assert vectors['ack']=={'ack':msg['runId']}
assert vectors['status']=={'status':'hold','runId':msg['runId']}
codec=Codec(os.environ['FRAME_LIB'])
for i,(op,key) in enumerate([(COMMAND,'command'),(SUBSCRIBE,'subscribe'),(ACK,'eventAck')],1):
    frame=codec.encode(1,i,True,vectors[key],op)
    assert codec.decode(frame)==(1,i,1,op,vectors[key])
    try:
        codec.decode(frame[:-1]+bytes([frame[-1]^1]))
    except ValueError:
        continue
    raise AssertionError('bad checksum accepted')
print('PASS worker settings, delivery, ACK, external CBOR vectors and CRC rejection')
