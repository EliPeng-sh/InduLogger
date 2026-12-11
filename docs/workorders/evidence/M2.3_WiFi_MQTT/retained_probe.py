import time, paho.mqtt.client as mqtt
log=[]
c=mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="probe-pub", protocol=mqtt.MQTTv311)
c.connect("broker.emqx.io",1883,30); c.loop_start()
r=c.publish("indulogger/68EE8F5AEE24/probe","RETAINED_TEST",qos=1,retain=True)
r.wait_for_publish(5); log.append(f"publish rc={r.rc} is_published={r.is_published()}")
time.sleep(2); c.disconnect(); c.loop_stop()
# fresh subscriber: retained should arrive on subscribe
got=[]
c2=mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="probe-sub", protocol=mqtt.MQTTv311)
c2.on_message=lambda s,u,m: got.append((m.topic,m.retain,m.payload))
c2.connect("broker.emqx.io",1883,30); c2.loop_start()
c2.subscribe("indulogger/68EE8F5AEE24/probe",qos=1)
t0=time.time()
while time.time()-t0<12 and not got: time.sleep(0.5)
c2.disconnect(); c2.loop_stop()
print("PUB:",log)
print("SUB got:",got if got else "NOTHING (retained not delivered)")
