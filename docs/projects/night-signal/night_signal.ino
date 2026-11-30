// Read ambient light from the photoresistor divider.
const uint8_t lightPin = A0;
// Read the push button using the Uno's internal pull-up.
const uint8_t buttonPin = 2;
// Drive the red LED from a PWM-capable pin.
const uint8_t ledPin = 9;
// Report the circuit's state every 40 milliseconds.
const unsigned long reportInterval = 40;
// Require the webpage to refresh its LED command within one second.
const unsigned long commandTimeout = 1000;
// Wait for 25 milliseconds of stable button contact.
const unsigned long debounceInterval = 25;

// Keep the most recent unfiltered button reading.
bool rawPressed = false;
// Keep the last debounced button state.
bool stablePressed = false;
// Count presses so each report can carry any press that occurred between frames.
uint16_t pressCount = 0;
// Remember when the raw switch reading last changed.
unsigned long buttonChangedAt = 0;
// Remember when the last report was sent.
unsigned long reportedAt = 0;
// Remember when the last valid command arrived.
unsigned long commandedAt = 0;
// Track the brightness currently applied to D9.
uint8_t appliedPwm = 0;

// Accumulate a decimal PWM value until the line ends.
uint16_t receivedValue = 0;
// Count up to three digits; four marks an invalid line.
uint8_t receivedDigits = 0;

// Configure the board once after power-on or reset.
void setup() {
  // Pull D2 high while the switch is open.
  pinMode(buttonPin, INPUT_PULLUP);
  // Make D9 an output for the LED.
  pinMode(ledPin, OUTPUT);
  // Begin with the LED off.
  analogWrite(ledPin, 0);
  // Use the same serial speed as the webpage.
  Serial.begin(115200);
}

// Apply a PWM value and keep a copy for the next report.
void setLed(uint8_t pwm) {
  // Update the output pin.
  analogWrite(ledPin, pwm);
  // Record the applied command.
  appliedPwm = pwm;
}

// Parse newline-terminated brightness commands without waiting for more bytes.
void readCommands(unsigned long now) {
  // Read only bytes that are already available.
  while (Serial.available() > 0) {
    // Take one character from the incoming stream.
    char incoming = Serial.read();
    // Collect digits until the line ends.
    if (incoming != '\n') {
      // Add a decimal digit if the line is still valid.
      if (receivedDigits < 3 && incoming >= '0' && incoming <= '9') {
        // Shift the value and append this digit.
        receivedValue = receivedValue * 10 + (incoming - '0');
        // Count the new digit.
        receivedDigits++;
      // Reject a fourth digit or any non-digit before the newline.
      } else {
        // Mark the line invalid.
        receivedDigits = 4;
      }
      // Wait for the rest of the command.
      continue;
    }
    // Apply a complete decimal command in the PWM range.
    if (receivedDigits > 0 && receivedDigits <= 3 && receivedValue <= 255) {
      // Set the physical LED brightness.
      setLed(receivedValue);
      // Keep the LED active while the page keeps sending commands.
      commandedAt = now;
    }
    // Clear the parsed value for the next line.
    receivedValue = 0;
    // Start the next line with no digits.
    receivedDigits = 0;
  }
}

// Convert a bouncing mechanical switch into one event per press.
void sampleButton(unsigned long now) {
  // Read LOW as pressed because the switch connects D2 to ground.
  bool pressed = digitalRead(buttonPin) == LOW;
  // Restart the debounce interval when the raw reading changes.
  if (pressed != rawPressed) {
    // Save the new raw state.
    rawPressed = pressed;
    // Record when the new state started.
    buttonChangedAt = now;
  }
  // Accept a changed state after it has remained steady for 25 milliseconds.
  if (rawPressed != stablePressed && now - buttonChangedAt >= debounceInterval) {
    // Update the filtered state.
    stablePressed = rawPressed;
    // Count the press transition only.
    if (stablePressed) {
      // Increment the press counter, which wraps after 65535.
      pressCount++;
    }
  }
}

// Read inputs, handle output commands, and report state continuously.
void loop() {
  // Reuse one timestamp for all work in this pass.
  unsigned long now = millis();
  // Set the LED from complete commands received from the browser.
  readCommands(now);
  // Turn off a lit LED if browser commands stop arriving.
  if (appliedPwm != 0 && now - commandedAt >= commandTimeout) {
    // Clear the output after the command timeout.
    setLed(0);
  }
  // Look for a new physical button press.
  sampleButton(now);
  // Send a report when the 40-millisecond interval has elapsed.
  if (now - reportedAt >= reportInterval) {
    // Start timing the next report.
    reportedAt = now;
    // Send the 10-bit light reading first.
    Serial.print(analogRead(lightPin));
    // Separate the light reading from the press count.
    Serial.print(',');
    // Send the cumulative count of debounced presses.
    Serial.print(pressCount);
    // Separate the press count from the applied PWM.
    Serial.print(',');
    // Finish the report with the applied brightness and a line ending.
    Serial.println(appliedPwm);
  }
}
