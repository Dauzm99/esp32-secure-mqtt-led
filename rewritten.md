  I have rewritten the project for a server-side Mosquitto broker (TLS on port 8883 +      
  username/password auth) on your Arch Linux laptop, MQTT encryption on the ESP32, and AES-
  128-CTR encrypted NVS credential storage (without Secure Boot / Flash Encryption).       
                                                                                           
  ### What Changed                                                                         
                                                                                           
  • ESP32 Sketch (MQTT/)                                                                   
      • MQTT.ino: Replaced the embedded PicoMQTT broker with a simple WiFiClientSecure +   
      PubSubClient MQTTS subscriber on port 8883. Verifies the Mosquitto server using      
      CA_CERT (tlsClient.setCACert), syncs UTC time in syncTime, subscribes to led/control 
      via onMqttMessage to control GPIO 2, publishes feedback on led/status, and supports  
      first-boot Serial provisioning (provisionFromSerial) plus runtime RESET              
      (checkSerialReset).                                                                  
      • nvs_creds.h: Moved into MQTT/ so Arduino IDE compiles directly; added mqttHost to  
      Credentials alongside Wi-Fi SSID/password and MQTT username/password (all encrypted  
      in NVS via AES-128-CTR with random hardware-TRNG IVs). Removed the stale root        
      nvs_creds.h.                                                                         
      • ca_cert.h: Holds CA_CERT, automatically populated when you run the certificate     
      script.                                                                              
  • Server-Side Mosquitto Broker (mosquitto/)                                              
      • mosquitto.conf: Configures Mosquitto with TLS 1.2+ on port 8883                    
      (require_certificate false, allow_anonymous false, password_file passwd).            
      • generate_certs.sh: Generates a self-signed Root CA (ca.crt/ca.key) and server      
      certificate (server.crt/server.key) with SAN entries for your laptop's LAN IP, 127.0.
      0.1, and localhost, verifies the chain, and automatically writes ca_cert.h. (Tested  
      with your installed OpenSSL 4.1.0.)                                                  
  • Documentation                                                                          
      • CODE_EXPLANATION.md: Complete line-by-line explanation of all 5 files (nvs_creds.h,
      ca_cert.h, MQTT.ino, mosquitto.conf, and generate_certs.sh).                         
      • README.md: Detailed guide covering the updated TLS architecture diagram, Arch Linux
      Mosquitto installation, certificate & password setup, firewall rules, Arduino IDE    
      flashing/provisioning, MQTTX TLS setup, CLI testing, and troubleshooting.            
  

  ### Quick Start
  
  1. Install Mosquitto and generate TLS certs for your laptop's LAN IP:
    sudo pacman -S mosquitto openssl
    cd mosquitto
    ./generate_certs.sh <YOUR_LAPTOP_LAN_IP>
    mosquitto_passwd -c passwd esp32user && chmod 600 passwd
    mosquitto -c mosquitto.conf -v
  
  2. In Arduino IDE, install PubSubClient, open MQTT.ino, upload, and enter your Wi-Fi +   
  Mosquitto credentials in Serial Monitor (115200 baud, Newline).
  3. Connect MQTTX to mqtts://localhost:8883 using mosquitto/certs/ca.crt and publish ON / 
  OFF to led/control.