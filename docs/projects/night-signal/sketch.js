// Initialize the scene at a midrange light reading.
let lightReading = 512;
// Save the previous press count after the first report in each session.
let lastPressCount = null;
// Record the time of the most recent flare.
let flareStartedAt = -Infinity;
// Remember the light level of the last static frame.
let drawnLight = null;
// Keep the active serial session while a port is open.
let session = null;
// Block a second connection attempt while a port is opening or closing.
let changingPort = false;
// Track whether the user selected the simulated controls.
let preview = false;
// Count simulated presses in the same range as the Uno counter.
let previewPresses = 0;
// Reuse one encoder for the decimal commands.
const encoder = new TextEncoder();

// Create the scene and connect the interactive elements.
function setup() {
  // Use fixed logical dimensions and let CSS fit the canvas to the screen.
  const scene = createCanvas(800, 450);
  // Place the canvas in the scene region.
  scene.parent('sky');
  // Describe the canvas for assistive technology.
  describe('A coastal lighthouse scene that darkens as the Arduino senses less light. A physical button draws a radiating flare.');
  // Connect or disconnect in response to the user's click.
  document.querySelector('#connect').addEventListener('click', toggleConnection);
  // Toggle the simulated inputs independently of the serial port.
  document.querySelector('#preview').addEventListener('click', togglePreview);
  // Refresh the brightness label and output on slider movement or keyboard input.
  document.querySelector('#brightness').addEventListener('input', updateBrightness);
  // Feed the simulated light slider into the regular report handler.
  document.querySelector('#preview-light').addEventListener('input', updatePreview);
  // Feed a simulated button press into the regular report handler.
  document.querySelector('#preview-press').addEventListener('click', pressInPreview);
  // Show the initial selected brightness.
  updateBrightness();
  // Show how to connect or preview the project.
  updateConnectionControls();
  // Mark the hardware readouts as awaiting a report.
  clearReadouts();
}

// Redraw the coast using the latest values received from the circuit.
function draw() {
  // Normalize the flare age over its 1.2-second lifetime.
  const flareProgress = (millis() - flareStartedAt) / 1200;
  // Skip rebuilding the scene while the light is unchanged and no flare is active.
  if (drawnLight === lightReading && flareProgress >= 1) return;
  // Remember static frames only so the last ring gets cleared when it fades.
  drawnLight = flareProgress < 1 ? null : lightReading;
  // Convert the 10-bit light reading to a fraction from zero to one.
  const daylight = lightReading / 1023;
  // Blend between the night and day colors.
  background(lerpColor(color('#111b38'), color('#f2a96b'), daylight));
  // Draw the stars, coast, and lighthouse without outlines.
  noStroke();
  // Give the stars more opacity as the sky gets darker.
  fill(255, 235, 190, 235 * (1 - daylight));
  // Place a stable pattern of 32 stars without random movement.
  for (let star = 0; star < 32; star++) {
    // Spread the stars across the upper section of the sky.
    circle(25 + (star * 197) % 751, 20 + (star * 89) % 230, 2 + star % 3);
  }
  // Blend the water color using the same light input.
  fill(lerpColor(color('#17284a'), color('#785369'), daylight));
  // Draw the water below the horizon.
  rect(0, 292, width, 158);
  // Color the silhouetted foreground.
  fill('#172431');
  // Draw the rocky headland under the tower.
  quad(0, 340, 157, 317, 356, 450, 0, 450);
  // Color the tower walls.
  fill('#f3d5a0');
  // Draw the tapered lighthouse tower.
  quad(127, 329, 138, 236, 166, 236, 177, 329);
  // Shade the lantern house and tower base.
  fill('#293241');
  // Draw the top room around the beacon.
  rect(130, 217, 44, 26, 3);
  // Cap the lantern room with a roof.
  triangle(125, 219, 152, 200, 179, 219);
  // Draw the tower door.
  rect(146, 302, 12, 27, 2);
  // Color the lantern window.
  fill('#ffc981');
  // Draw the source of the button-triggered flare.
  rect(145, 224, 14, 9, 2);
  // Draw only while the most recent press is still animating.
  if (flareProgress < 1) {
    // Leave the water and tower visible through the ring.
    noFill();
    // Fade the expanding amber ring out toward the end.
    stroke(255, 222, 153, 255 * (1 - flareProgress));
    // Set the width of the animated outline.
    strokeWeight(3);
    // Expand the ring from 20 to 340 pixels around the lantern.
    circle(152, 229, 20 + 320 * flareProgress);
  }
}

// Update controls and status to match the current serial or preview state.
function updateConnectionControls(message) {
  // Identify the physical connection button.
  const connect = document.querySelector('#connect');
  // Identify the preview toggle.
  const previewButton = document.querySelector('#preview');
  // Disable conflicting controls during port changes.
  connect.disabled = changingPort || !navigator.serial;
  // Keep preview unavailable during a real connection or transition.
  previewButton.disabled = changingPort || Boolean(session);
  // Offer to disconnect when a real serial session is open.
  connect.textContent = session ? 'Disconnect' : 'Connect Arduino';
  // Offer to leave preview when the simulated controls are visible.
  previewButton.textContent = preview ? 'Exit preview' : 'Preview without Arduino';
  // Reveal or hide the simulated controls.
  document.querySelector('#preview-controls').hidden = !preview;
  // Show the current status or a more specific message supplied by the caller.
  document.querySelector('#status').textContent = message ?? (preview ? 'Simulation · Arduino disconnected' : 'Arduino disconnected');
}

// Blank the telemetry when it belongs to a previous session.
function clearReadouts() {
  // Use the next received press count as a baseline.
  lastPressCount = null;
  // Return the sky to its initial value.
  lightReading = 512;
  // Remove any remaining flare.
  flareStartedAt = -Infinity;
  // Clear the displayed ADC reading.
  document.querySelector('#reading').textContent = '—';
  // Clear the reported LED duty cycle.
  document.querySelector('#applied').textContent = '—';
}

// Open a serial connection or cancel the active connection's read loop.
async function toggleConnection() {
  // Block the controls while the port opens or closes.
  changingPort = true;
  // Cancel the read loop when the user disconnects.
  if (session) {
    // Keep the user's disconnect message for cleanup.
    session.stopMessage = 'Arduino disconnected';
    // Show the state until the port has been released.
    updateConnectionControls('Closing serial port…');
    // Let the active connection release its own stream locks.
    await session.reader.cancel().catch(() => {});
    // Leave the connection to its cleanup block.
    return;
  }
  // Invite the user to choose a serial device.
  updateConnectionControls('Select the Uno serial port…');
  // Keep the port available for cleanup once it opens.
  let port;
  // Keep both stream locks in one session.
  let active;
  // Keep the heartbeat handle so it can be stopped.
  let timer;
  // Default to the disconnected message if the chooser is canceled.
  let status;
  // Own the port from selection through cleanup.
  try {
    // Open the chooser directly from the button click.
    const selected = await navigator.serial.requestPort();
    // Match the speed in the Arduino sketch.
    await selected.open({ baudRate: 115200 });
    // Record the open port before acquiring its stream locks.
    port = selected;
    // Acquire the two locks for the duration of the connection.
    active = { reader: port.readable.getReader() };
    // Acquire the write lock after saving the reader for cleanup.
    active.writer = port.writable.getWriter();
    // Make the session available to the slider and disconnect button.
    session = active;
    // Replace simulated inputs with the physical connection.
    preview = false;
    // Reset the readings and button baseline.
    clearReadouts();
    // Let the user disconnect even before the first reply.
    changingPort = false;
    // Wait for a frame after the Uno boots.
    updateConnectionControls('Port open · waiting for Night Signal firmware…');
    // Keep the LED command current four times a second.
    timer = setInterval(() => sendBrightness(), 250);
    // Read reports until the port closes or a read fails.
    await readReports(active);
    // Explain an unexpected end of the stream.
    status = 'Serial stream ended. Check the USB cable and reconnect.';
  // Report failures while leaving a canceled chooser quiet.
  } catch (error) {
    // Distinguish errors opening the port from errors reading it.
    if (error.name !== 'NotFoundError') status = `${session ? 'Serial read ended' : 'Could not open the port'}. ${error.message}`;
  // Release the serial resources through a single cleanup path.
  } finally {
    // Prevent new writes or connections while releasing the port.
    session = null;
    // Disable the controls until USB locks are released.
    changingPort = true;
    // Stop refreshing the LED command.
    clearInterval(timer);
    // Wait for the current command to finish before releasing its lock.
    await active?.writing;
    // Release the write lock.
    active?.writer?.releaseLock();
    // Release the read lock.
    active?.reader.releaseLock();
    // Return the port to the browser.
    await port?.close().catch(() => {});
    // Clear hardware telemetry while preserving an open offline preview.
    if (!preview) clearReadouts();
    // Let the user connect again.
    changingPort = false;
    // Prefer a requested disconnect or write-error message.
    updateConnectionControls(active?.stopMessage ?? status);
  }
}

// Read and validate the Uno's newline-delimited ADC, press count, and PWM values.
async function readReports(active) {
  // Decode incoming bytes as text.
  const decoder = new TextDecoder();
  // Keep the last partial report between reads.
  let partial = '';
  // Read until the stream ends or the connection is canceled.
  while (!active.stopMessage) {
    // Wait for the next serial chunk.
    const { value, done } = await active.reader.read();
    // Stop on a canceled or closed stream.
    if (done || active.stopMessage) return;
    // Separate complete reports from the incomplete tail.
    const lines = (partial + decoder.decode(value, { stream: true })).split('\n');
    // Save the tail for the next chunk.
    partial = lines.pop();
    // Mark an overlong report invalid until its newline arrives.
    if (partial.length > 32) partial = '!';
    // Handle every report completed in this chunk.
    for (const line of lines) {
      // Match the three decimal fields and optional carriage return.
      const fields = /^(\d{1,4}),(\d{1,5}),(\d{1,3})\r?$/.exec(line);
      // Ignore malformed reports.
      if (!fields) continue;
      // Convert the captured fields to numbers.
      const [light, presses, applied] = fields.slice(1).map(Number);
      // Ignore values outside the firmware's ranges.
      if (light > 1023 || presses > 65535 || applied > 255) continue;
      // Update the canvas state and show the Uno's readings.
      applyReport(light, presses, applied);
      // Update the connection status and LED as soon as the Uno answers.
      if (!active.ready) {
        // Allow outgoing brightness commands.
        active.ready = true;
        // Show that the hardware is live.
        updateConnectionControls('Arduino connected · live inputs');
        // Send the current brightness immediately.
        sendBrightness();
      }
    }
  }
}

// Map decoded circuit readings into the scene and the visible readouts.
function applyReport(light, presses, applied) {
  // Use the new ADC reading on the next draw call.
  lightReading = light;
  // Detect a new press even when the counter wraps to zero.
  if (lastPressCount !== null && presses !== lastPressCount) {
    // Begin a fresh flare at the current sketch time.
    flareStartedAt = millis();
  }
  // Store the count for comparison with the next report.
  lastPressCount = presses;
  // Show the raw value and its full-scale ADC code.
  document.querySelector('#reading').textContent = `${light} / 1023`;
  // Show the board's PWM as a whole percentage and command value.
  document.querySelector('#applied').textContent = `${Math.round(applied / 255 * 100)}% · ${applied} / 255`;
}

// Send the latest brightness without queuing overlapping USB writes.
function sendBrightness() {
  // Keep this write tied to the current connection.
  const active = session;
  // Wait for the firmware, and skip writes during shutdown or an outstanding write.
  if (!active?.ready || active.stopMessage || active.writing) return;
  // Read the slider and terminate the command as the Uno expects.
  const command = encoder.encode(`${document.querySelector('#brightness').value}\n`);
  // Keep a reference to the write until it finishes.
  active.writing = active.writer.write(command)
    // End the connection if the write fails.
    .catch(error => {
      // Preserve a user-requested disconnect message.
      active.stopMessage ??= `Serial write ended. ${error.message}`;
      // Unblock the read loop so it can close the port.
      void active.reader.cancel().catch(() => {});
    })
    // Let the next slider input or heartbeat send its latest value.
    .finally(() => {
      // Mark the writer as available.
      active.writing = null;
    });
}

// Reflect slider movement and send it to the active Arduino or preview.
function updateBrightness() {
  // Read the current 8-bit slider setting.
  const pwm = Number(document.querySelector('#brightness').value);
  // Show the requested duty cycle as a rounded percentage.
  document.querySelector('#requested').textContent = `${Math.round(pwm / 255 * 100)}%`;
  // Update the physical LED when a port is connected.
  sendBrightness();
  // Update simulated telemetry when preview is active.
  if (preview) updatePreview();
}

// Enter or leave a clearly marked simulation.
function togglePreview() {
  // Switch the preview state when its button is clicked.
  preview = !preview;
  // Reset the virtual press count.
  previewPresses = 0;
  // Clear telemetry and discard the old button baseline.
  clearReadouts();
  // Refresh the labels and show or hide the simulated inputs.
  updateConnectionControls();
  // Start preview with a baseline report.
  if (preview) updatePreview();
}

// Pass a simulated sensor reading and LED value into the normal scene logic.
function updatePreview() {
  // Read the simulated ADC code.
  const light = Number(document.querySelector('#preview-light').value);
  // Use the selected brightness as the simulated Uno's response.
  const pwm = Number(document.querySelector('#brightness').value);
  // Apply the same values that a real serial report carries.
  applyReport(light, previewPresses, pwm);
}

// Simulate a physical button press for offline exploration.
function pressInPreview() {
  // Advance the virtual count with the same wraparound as the firmware.
  previewPresses = (previewPresses + 1) % 65536;
  // Deliver another simulated frame so draw can start the flare.
  updatePreview();
}
