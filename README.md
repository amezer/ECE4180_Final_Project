# Final Project: Pomodoro Robot

## Overview
This project is an interactive Pomodoro desktop robot assistant named Pomo, built with UM Tiny S3. Unlike a traditional Pomodoro timer that only counts down time, Pomo is designed to encourage users to stay focused and engaged while working. 

Pomo hosts a private WiFi webpage that users can access from their phone or laptop. Through this webpage, the user can setup timers and manage their todo list, allowing Pomo to function both as a focus timer and a lightweight productivity assistant. When the timer is active, Pomo visually displays the countdown timer and alerts the user when the session is completed. 

In addition, Pomo is designed to feel more interactive than a standard productivity tool. It detects when a user is nearby and changes its behavior and expressions depending on the current state Pomo is in. These expressions make Pomo feel more like a companion rather than a simple clock.

Overall, this project aims to combine productivity support with playful interaction by creating a robot that provides visual feedbacks, personality, and a more engaging Pomodoro experience.

---

## What Each Peripheral Does
### UM Tiny S3
The UM Tiny S3 is a compact board based on the ESP32-S3 microcontroller, and it serves at the main control center for this project. It is responsible for coordinating all the robot's state, handling all the peripheral I/Os (including the uLCD display, NeoPixel stick, push button inputs, ToF sensor, servo, and buzzer), and hosting the WiFi page. This specific microcontroller is used due to its dual core nature, allowing Pomo to handle user interactions and screen displays at the same time. 

### uLCD
The uLCD is used as the visual display for the robot. It is mainly responsible for displaying Pomo's facial expressions, such as idle, happy, sleep, or graphics for the timer countdown. This part allows the robot to communicate its current state to the user in a more expressive and engaging way compared to a standard text-based timer.

### NeoPixel Stick
The NeoPixel LEDs provides color-based visual feedbacks for different robot states, which are indicated by the colors and lighting patterns. The LEDs makes the robot's behavior easier to understand at a glance and reinforces its functionality as a desktop companion. 

### Time of Flight (ToF) Sensor
The ToF sensor is used to detect whether the user is nearby the robot. This part enables Pomo to react based on user presence, such as waking up from sleep mode when the user approaches or switching to a more active state. This part enables the robot to be context-aware and interactive.

### Push Buttons
The forward, backward, and enter buttons allow the user to cycle through and select a favorite color.

### Buzzer
The buzzer provides an audio alert when the timer is up.

### Servo
The servo motor is responsible for controlling the head motion for Pomo. Due to space and power constraints, only one servo is used for this project and hence, the robot can only rotate the head on the x-axis.

---

## Challenges / Issues Encountered
Issue 1
- Problem: Started the project with ESP32-C6. The uLCD screen drawing speed was slow, so clearing and redrawing the screen repeatedly causes the screen to flicker.
- Solution: Tried changing the baud rate to anything above 9600, and the uLCD screen no longer draws. Switched to UM Tiny S3 and it fixed the drawing speed. 

Issue 2
- Problem: The timer countdown does not refresh on the webpage.
- Solution: Added a status field for the webserver to make sure the timer syncs up.

Issue 3
- Problem: Timer countdown and uLCD screen drawing not matching up when they are handled on the same core. 
- Solution: Split tasks for handling the timer and the screen drawing and attatch them to different cores on the S3. 

Issue 4
- Problem: S3 not getting recognized by the serial ports after trying the boot reset.
- Solution: The ToF sensor was shorted with poor soldering. Problem solved after resoldering. 

Issue 5
- Problem: WiFi connection for S3 is inconsistent. WiFi.softAP() sets up and is able to print the ip address but no device is able to connect to it. 
- Solution: Added in longer delays between each API calls and added WiFi.setTxPower(WIFI_POWER_8_5dBm) to lower the power draw. This stablizes the WiFi connection.

---

## How This Project Is Different From Similar Ones
Unlike a traditional Pomodoro timer that only counts down time, Pomo can act as an interactive desktop companion that supports productivity through both function and personality. Instead of only displaying a timer, Pomo provides visual expressions, lighting and audio feedback, and state-based behaviors that make the experience feel more engaging and humen-centered. 

Pomo is also different from a standard web-based productivity tool because it combines both hardware and wireless interaction in one system. Users can access a the webpage to set timers and manage a todo list, while the robot itself responds through its display LEDs, buzzer, and behavior changes. By combining productivity features with physical interaction and expressive feedback, Pomo goes beyond being a simple clock and becomes a companion when users need to concentrate. 

In addition, Pomo includes a personalization element that is not usually present in similar projects. Users can customize the robot by setting a user name and a favorite color, allowing the robot to feel more personalized and tailored to the user.

---

## What I Would Add With More Time / Resources
Given more time and resources, I would focus on getting a camera that I can add on to the robot so it can react based on user's expressions instead of a simple distance sensor. In addition, I would add a microphone that allows audio inputs. This opens up the possiblity to hook up a LLM model that allows the users to talk and interact to Pomo. This potential feature can replace the push buttons and create a "contact-less" robot. 

For some visual upgrades, I would add in a microSD card for the uLCD screen so it can display a picture instead of redrawing the screen to fix some of the flickering. In addition, instead of using cardboards for the robot body, I would use 3D printed parts for the robot to be stronger and more stable.

---

## How to Run the Project
### Hardware Needed
- UM Tiny S3
- uLCD (uLCD-144-G2)
- NeoPixel stick
- Time of Flight sensor (VL53L0X)
- Buzzer
- Push Buttons
- Servo
- Powerbank with USB-C

### Software / Libraries
- `Preferences.h` (https://docs.espressif.com/projects/arduino-esp32/en/latest/tutorials/preferences.html)
- `Adafruit_NeoPixel.h` (https://adafruit.github.io/Adafruit_NeoPixel/html/index.html)
- `esp_sleep.h` ( https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/system/sleep_modes.html
)
- `Wire.h` (https://www.arduino.cc/en/Reference/wire)
- `Adafruit_VL53L0X.h` ( https://adafruit.github.io/Adafruit_VL53L0X/html/index.html
)
- `Goldelox_Serial_4DLib.h` ( https://github.com/4dsystems/Goldelox-Serial-Arduino-Library
)
- `Goldelox_Const4D.h` ( https://github.com/4dsystems/Goldelox-Serial-Arduino-Library
)
- `WiFi.h` ( https://docs.espressif.com/projects/arduino-esp32/en/latest/api/wifi.html)
- `WebServer.h` ( https://github.com/espressif/arduino-esp32/blob/master/libraries/WebServer/src/WebServer.h)
- `ESP32Servo.h` (https://docs.arduino.cc/libraries/esp32servo/)
- `math.h` (https://cppreference.com/c/header)

### Setup
1. Wire all peripherals to the UM Tiny S3 according to the circuit diagram.
2. Install all required libraries.
3. Flash code on to the microcontroller.
4. Power up the board and connect to the WiFi "Pomo".
5. Access the webpage via the returned IP address shown in the serial monitor.
6. Interact and explore Pomo!

---

## Demo / Media
### Circuit Diagram
![Circuit Diagram](circuit_diagram/circuit_diagram.png)

### State Machine Flowchart
![State Machine Flowchart](state_machine.png)

### Pomo Displays At Different States
#### Happy state
![HAPPY](demo/happy.png)
- This state is triggered when user presence is detected.

#### Harvest state
![HARVEST](demo/harvest.jpg)
- This state is only triggered after a timer attatched to a task is elapsed. The screen will display how many Pomodoros (timers completed for this task, indicated by the tomato symbol on the website) this tasks has.

#### Idle state
![IDLE](demo/idle.jpg)
- This is the default fall back state.
- The color of the NeoPixel is consistent with the favorite color set by the user through the push buttons.

#### Sleep state
![SLEEP](demo/sleep.jpg)
- In sleep mode, WiFi, NeoPixel, and servo are disabled.

#### Interactive state
![INTERACTIVE](demo/timer.jpg)
- This state is triggered whenever the timer on the webpage is set and exited when timer elapsed.
- When the timer is active, the screen will display the progress of the current timer.

#### Example Webpage
![Webpage](demo/webpage.png)
- Settings is a collapsable, and users can input their desired user name. This username is set in non volatile memory.
- Webpage color theme is based on the chosen favorite color through cycling the push buttons.

---

## Repository Contents
- `final_proj.ino` – main Arduino code
- `README.md` – project report
- circuit_diagram folder - KiCad files for circuit diagram, including the png file
- `state_machine.drawio` - original file for flowchart
- `state_machine.png` - png file for flowchart
- demo folder - image files for demo
---

## Authors
- Jocelyn Shao Her Ho
- GTID: 903793448