/*LIBRARIES*/
#include <MyLogin.h>               // where WiFi credentials and Telegram bot token and chat_id are saved       
#include "MyHeader.h"              //Contains project functions 

//ThingsSpeak API and Server Name
const char* ThingSpeak_serverName = "http://api.thingspeak.com/update";
const char* ThingSpeak_apiKey_data = MY_ThingSpeak_apiKey_data; //per monitorare i dati della centralina
const char* ThingSpeak_apiKey_system = MY_ThingSpeak_apiKey_system; //per monitorare il funzionamento della centralina
/*TIMERS*/
Ticker timerPompa;    // Timer per la pompa
Ticker timerSensori;  // Timer per richedere nuovi dati ai sensori (es. ogni 30 min), impostiamo il campionamento dei sensori e l'invio dati a Thingspeak ogni 30 min

//Import of MyLogin.h credentials
const char* SSID = MY_SSID1;
const char* PASSWORD = MY_PASSWORD1;
const char* BOT_TOKEN = BOT_TOKEN_IRRIGATOR;
const char* CHAT_ID = CHAT_ID_BOT_IRRIGATOR;
const char* GROUP_ID=GROUP_ID_IRRIGATOR;
const char* AUTHOR_EMAIL=MY_AUTHOR_EMAIL;
const char* AUTHOR_APP_PASS=MY_AUTHOR_APP_PASS;
const char* AUTHOR_NAME=MY_AUTHOR_NAME;

WiFiClientSecure client;    //define the client for the Wifi Connection                
UniversalTelegramBot bot(BOT_TOKEN, client);  //define the bot

/*FLAGS*/
bool watering_pump1 = false;  //not watering pump 1
bool watering_pump2 = false;  //not watering pump 2
bool watering_reset=false;    //not watering any pump
unsigned long wateringEnd = 0; 
unsigned long lastBotCheck = 0;  // Tempo dell'ultimo controllo Telegram
volatile bool end_readsensors = false;
volatile bool end_irrigation = false;

/*SENSORI*/
// Inizializzazione Sensori con pin analogici ESP32 per i sensori di umidità del terreno
SoilSensor sensor1(36, "Sensore n.1", 3600, 1000);  //SVP
SoilSensor sensor2(35, "Sensore n.2", 3600, 1000);  //P35
SoilSensor sensor3(34, "Sensore n.3", 3600, 1000);  //P34
SoilSensor sensor4(39, "Sensore n.4", 3600, 1000);  //SVN
SoilSensor sensor5(32, "Sensore n.5", 3600, 1000);  //P32
const int HALL_SENSOR=25; //Hall Sensor PIN for the anemometer P25
const int RAIN_SENSOR=33;
const int VCC_RAIN_SENSOR=26;
//const int VCC_BATT=12; //misura tensione batteria
AirSensor sensor_dht(4, DHT11); //Pin per sensore dht pin 13 P13

/*RELAYS*/
const int RELAY_1=27;  //Pin per RELAY_1 P16
const int RELAY_2=14;  //Pin per RELAY_2 P17

/*MENU' RESET*/
const char* MotivoReset() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:  return "Accensione";
    case ESP_RST_SW:       return "Riavvio software";
    case ESP_RST_PANIC:    return "Crash (panic)";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      return "Watchdog";
    case ESP_RST_BROWNOUT: return "Brownout (alimentazione)";
    default:               return "Altro";
  }
}

void setup() {
  //DHT and Soil Moisture sensor SETUP
  sensor_dht.begin();
  sensor1.begin();
  sensor2.begin();
  sensor3.begin();
  sensor4.begin();
  sensor5.begin();

//Inizializza il Watchdog con timeout per Telegram
  esp_task_wdt_config_t wdt_config = {
  .timeout_ms = WDT_TIMEOUT * 1000, 
  .idle_core_mask = (1 << portNUM_PROCESSORS) - 1, 
  .trigger_panic = true 
  };
  esp_task_wdt_reconfigure(&wdt_config);
  // Aggiunge il loop corrente al controllo del Watchdog
  esp_task_wdt_add(NULL);

  //SSL Certificate for Telegram
  client.setInsecure();
  client.setHandshakeTimeout(60000);  // 60 secondi di timeout per aspettare il server di Telegram (in caso di connessione lenta)

  //Establish a Wifi connection: ConnectToWifi()
  ConnectToWifi();

  bot.sendMessage(GROUP_ID, String("🔄 Boot. Motivo: ") + MotivoReset(), ""); // stampa motivo del reset
  
  // Impostazioni orario per l'Italia (GMT+1 e 1 ora di ora legale) per i timer (time.h)
  // Set NTP config time
  //configTime(3600, 3600, "it.pool.ntp.org");
  timerSensori.attach(1800, []() {//Imposta il timer per i dati ogni 30 minuti (1800 secondi)
    end_readsensors = true;
  });  

  //Impostazioni GPIO
  pinMode(RELAY_1, OUTPUT);            //Set RELAY_1 pin as output
  pinMode(RELAY_2, OUTPUT);            //Set RELAY_2 pin as output
  pinMode(RAIN_SENSOR, INPUT);
  pinMode(VCC_RAIN_SENSOR, OUTPUT);
  pinMode(HALL_SENSOR, INPUT_PULLUP);  // Set sensor pin as input
  // Collega l'interrupt: 
  // 1. Quale pin? (usiamo digitalPinToInterrupt per sicurezza)
  // 2. Quale funzione chiamare? (ContaImpulsi)
  // 3. Quando? FALLING significa "quando il segnale passa da HIGH a LOW" (il magnete è arrivato)
  attachInterrupt(digitalPinToInterrupt(HALL_SENSOR), ContaImpulsi, FALLING);
  
  //Inizializzazioni GPIO
  digitalWrite(RELAY_1, LOW);  //alimentazione pompa spenta (low->pompa spenta)
  digitalWrite(RELAY_2, LOW);  //alimentazione pompa spenta (low->pompa spenta)
}

void loop() {
  //Reset timer del Watchdog
  esp_task_wdt_reset();

  //While connection is down: AutoReconnect()
  if (WiFi.status() != WL_CONNECTED) {
    AutoReconnect();
  }
  else{
    //CheckAndSendDailyEmail();
    CalcolaVentoOgniMinuto();//ogni 60sec contiamo il numero di impulsi del sensore hall per stimare la velocità del vento.
  if (end_readsensors == true) { //quando scatta il timer dei 30 minuti leggo i sensori e invio i dati a ThingSpeak
    InviaDatiThingSpeak(); // Chiamiamo la nuova funzione!
    end_readsensors = false; // Riazzera l'allarme
  }
  if (end_irrigation) {
    end_irrigation = false;
    StopWatering();
  }
  //Control new messages from Telegram HandleNewMessages() every 3 seconds
  //Read incoming messages (one at a time) and do a switch case construct, calling the appropraite functions)
  if (millis() - lastBotCheck > 3000) {
    HandleNewMessages();
    lastBotCheck = millis();
  }
  }
}