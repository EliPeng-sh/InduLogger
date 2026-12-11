import time, paho.mqtt.client as mqtt
# single session: publish retained, then SUBSCRIBE to own topic without reconnect
c=mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="probe3", protocol=mqtt.MQTTv311)
got=[]
c.on_message=lambda s,u,m: got.append((m.topic,m.retain,m.payload))
c.connect("broker.emqx.io",1883,30); c.loop_start()
r=c.publish("indulogger/68EE8F5AEE24/probe2","SELF_TEST",qos=1,retain=True)
r.wait_for_publish(5)
c.subscribe("indulogger/68EE8F5AEE24/probe2",qos=1)
t0=time.time()
while time.time()-t0<12 and not got: time.sleep(0.5)
print("same-session sub got:",got if got else "NOTHING")
# also try a NON-retained publish to confirm data path works at all
got2=[]
c.on_message=lambda s,u,m: got2.append((m.topic,m.retain,m.payload))
c.publish("indulogger/68EE8F5AEE24/probe2","NONRET",qos=1,retain=False)
t0=time.time()
while time.time()-t0<6 and not got2: time.sleep(0.5)
print("non-retained got:",got2 if got2 else "NOTHING")
c.disconnect(); c.loop_stop()
