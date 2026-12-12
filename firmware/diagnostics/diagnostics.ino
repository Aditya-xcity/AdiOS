
#include <Wire.h>
#include <LiquidCrystal_I2C.h>

#define WHITE_LED 7
#define BUZZER 8
#define RED_LED 9
#define BLUE_LED 10

LiquidCrystal_I2C lcd(0x27, 16, 2);

void resetOutputs() {
  noTone(BUZZER);
  digitalWrite(BUZZER, LOW);
  digitalWrite(WHITE_LED, LOW);
  digitalWrite(RED_LED, LOW);
  digitalWrite(BLUE_LED, LOW);
}

void testLED(int pin) {
  resetOutputs();

  Serial.print(F("Testing pin D"));
  Serial.println(pin);

  digitalWrite(pin, HIGH);
  delay(2000);
  digitalWrite(pin, LOW);

  Serial.println(F("TEST COMPLETE"));
}

void testBuzzer() {
  resetOutputs();

  int frequencies[] = {
    250, 440, 500, 1000, 1500, 2000, 3000, 4000
  };

  for (int frequency : frequencies) {
    Serial.print(F("Frequency: "));
    Serial.println(frequency);

    tone(BUZZER, frequency);
    delay(1000);
    noTone(BUZZER);
    delay(500);
  }

  resetOutputs();
  Serial.println(F("TEST COMPLETE"));
}

void scanI2C() {
  Serial.println(F("Scanning I2C..."));

  for (byte address = 1; address < 127; address++) {
    Wire.beginTransmission(address);

    if (Wire.endTransmission() == 0) {
      Serial.print(F("Device found: 0x"));
      Serial.println(address, HEX);
    }
  }

  Serial.println(F("TEST COMPLETE"));
}

void testLCD() {
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(F("0123456789ABCDEF"));
  lcd.setCursor(0, 1);
  lcd.print(F("ABCDEFGHIJKLMNOP"));

  Serial.println(F("TEST COMPLETE"));
}

void setup() {
  Serial.begin(9600);

  pinMode(WHITE_LED, OUTPUT);
  pinMode(RED_LED, OUTPUT);
  pinMode(BLUE_LED, OUTPUT);
  pinMode(BUZZER, OUTPUT);

  resetOutputs();

  Wire.begin();
  lcd.init();
  lcd.backlight();

  lcd.setCursor(0, 0);
  lcd.print(F("AdiOS v0.0.1"));
  lcd.setCursor(0, 1);
  lcd.print(F("Diagnostic Mode"));

  Serial.println(F("AdiOS DIAGNOSTICS READY"));
  Serial.println(F("1 - White LED"));
  Serial.println(F("2 - Red LED"));
  Serial.println(F("3 - Blue LED"));
  Serial.println(F("4 - Buzzer"));
  Serial.println(F("5 - LCD"));
  Serial.println(F("6 - I2C Scan"));
  Serial.println(F("0 - Reset outputs"));
}

void loop() {
  if (!Serial.available()) return;

  char command = Serial.read();

  switch (command) {
    case '1': testLED(WHITE_LED); break;
    case '2': testLED(RED_LED); break;
    case '3': testLED(BLUE_LED); break;
    case '4': testBuzzer(); break;
    case '5': testLCD(); break;
    case '6': scanI2C(); break;
    case '0': resetOutputs(); break;
  }
}
