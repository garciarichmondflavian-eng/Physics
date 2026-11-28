# Flood Alert SMS - web app

Flow: **Start -> enter mobile number -> OTP by SMS -> linked page -> Send test SMS**.

## Run it
1. Flash `src/esp8266_sms_gateway.cpp` to the ESP8266 (needs your `secrets.private_keys.h`).
2. Note the IP in the Serial Monitor (115200).
3. Open `flood-alert-app/index.html` (or `python3 -m http.server 8000` in this folder, then http://localhost:8000).
4. Tap the (i) icon bottom-right, enter the device address, Save. Phone and ESP must share Wi-Fi.
   No hardware yet? Tick **Demo mode**: the code appears on screen instead of by SMS.

## Landing photo
Drop a rain/flood photo of the Philippines at `flood-alert-app/assets/hero.jpg`. It fades into the gradient automatically.
Change the name in `index.html` (search "Placeholder") and the contact email in the Contacts block.

## Gateway API
| Route | Body | Result |
|---|---|---|
| POST `/api/otp/send` | `phone` | texts a 6-digit code (valid 5 min, 30 s resend gap) |
| POST `/api/otp/verify` | `phone`, `code` | saves the number (max 3, 5 tries per code) |
| POST `/api/test` | `phone` | thank-you SMS to that linked number only |
| POST `/api/remove` | `n` | removes a saved number |
