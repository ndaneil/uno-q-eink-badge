# Eink wireless gadget conference badge

When thinking of cool maker conferences, the hackable badge is the first thing one usually thinks about. It often features shiny LEDs, cool chips and an interesting design. For the Autodesk University 2027 Product contest, I have designed the perfect conference badge which brings interactivity to large gatherings. The badge features a large, 4.2" e-ink display, 12 RGB LEDs and 5 buttons to navigate the onboard UI.

With the Arduino Uno Q at the heart of the device, wireless connectivity is supported out of the box, allowing both WiFi connections and BLE, the latter of which is crucial for the interactivity. The badge not only shows your name, but it also lights up, when someone is nearby, showing their name at the bottom of your badge too. This is achieved using Bluetooth Low Energy. All badges act as BLE beacons, as well as listeners, scanning for nearby badges.

For the badge hardware, I have designed a custom PCB in KiCad, as well as a custom 3D-printed housing in Autodesk Fusion. In this guide, I mainly document the hardware-part of the device.

# BOM

Apart from the custom PCB I ordered from PCBWay and the 3D-printed housing I have printed myself, all other components are off-the shelf:
 - Arduino Uno Q
 - WeAct 4.2" Epaper display (B/W, 400x300)
 - 5 x 12x12mm push buttons
 - 1 x SPDT slide switch
 - 0.1" headers for the Uno Q header pins
 - 1 x MT3608 boost converter
 - 1 pair of battery JST connectors
 - 1 x 18650 LiFePO4 battery cell with protection circuitry
 - USB-C TP5000 LiFePO4 battery charger board
 - 12 x 10uF 0805 ceramic capacitors
 - 12 x 5050 WS2012b RGB LEDs
 - 4 x M3 Brass heat insert nuts
 - 4 x M3 nuts
 - 4 x M3 16mm screws
 - Wires for connecting the power circuits

# PCB design

First, I created the schematic, wiring up the Uno Q's Arduino-compatible header to the E-ink panel, LEDs and push buttons:
<p align="center"><img src="./images/schem.png" width="80%"></p>
For that, I had to create a custom footprint and schematic for the E-ink module, as it had to feature cutouts for the components located on the back of the display:
<p align="center"><img src="./images/custommodule-eink.png" width="80%"></p>
Then, when arranging the components, I have placed the buttons and LEDs below the display, while the Uno Q's connection was behind the E-ink panel:
<p align="center"><img src="./images/pcb.png" width="80%"></p>
I then ordered the PCBs from PCBWay and waited for the package to arrive.

# PCB Assembly

After a two-week delay at customs, my package had arrived and I could start the assembly. First, I have soldered in the SMT components using solder paste and reflowing: 
<p align="center"><img src="./images/pcb-smt.jpg" width="80%"></p>
Then I soldered in the THT components: the Uno Q's header pins, the E-ink display and the push buttons:
<p align="center"><img src="./images/pcb-tht.jpg" width="80%"></p>
I could then connect the Uno Q and test if my PCB actually worked:
<p align="center"><img src="./images/pcb-tht-uno-q.jpg" width="80%"></p>
Using Claude, I wrote a small test app to see if everything worked:
<p align="center"><img src="./images/test-ok.jpg" width="80%"></p>
To my surprise, everything worked. With that done, I could move on to designing the casing in Autodesk Fusion:
<p align="center"><img src="./images/fusion.png" width="80%"></p>
I opted for a case which covers the back of the badge only, while keeping the PCB asc the top cover of the housing. I have added four holes at the corners of the Eink display panel to both the PCB and the housing. With the holes in the housing, I added brass heat insert nuts.
After 3D printing the case: 
<p align="center"><img src="./images/casing-1.jpg" width="80%"></p>
And after adding the brass inserts:
<p align="center"><img src="./images/casing-2.jpg" width="80%"></p>
I then assembled the power wires, connecting the LiFePO4 battery charger to the battery connector, the slide switch, and the MT3608 boost converter, which I then set to 5V output and later connected to the J7 pin pair on my PCB.
<p align="center"><img src="./images/wires.jpg" width="80%"></p>
Then I used hot glue to secure the components in the housing:
<p align="center"><img src="./images/casing-connected.jpg" width="80%"></p>
I then added the screws with the M3 nuts between the PCB and the E-ink display:
<p align="center"><img src="./images/casing-closed.jpg" width="80%"></p>
With that, the hardware-part was complete.

# Software and badge functions

To run the software, the Arduino App Lab is needed. Setting up the Arduino uno Q is pretty easy. For an other contest, I have already documented the process. Please check out the steps there to see how to set up the board and run an app: [https://www.hackster.io/ndaniel/wireless-sensing-security-system-7b9ad9](https://www.hackster.io/ndaniel/wireless-sensing-security-system-7b9ad9).

The Uno Q Apps created are available in this project's GitHub repository. As mentioned earlier, I used Claude to create a test app. Additionally, I have used AI to write the other app as well, which is the main badge app.
The app has a setup screen:
<p align="center"><img src="./images/sw-menu.jpg" width="80%"></p>
It is possible to set the animation type, the sensitivity of the nearby badge detection (RSSI threshold), and change the name displayed on the badge:
<p align="center"><img src="./images/sw-name-edit.jpg" width="80%"></p>
After setting my name, I was ready to test out the nearby badge detection functionality:
<p align="center"><img src="./images/sw-badge-main.jpg" width="80%"></p>
For that, I had to assemble a second badge. After loading the same app onto that one as well, I could finally test out the nearby badge detection. As can be seen below, the LEDs light up, and the other person's name appears on my badge as well:
<p align="center"><img src="./images/sw-nearby.jpg" width="80%"></p>
With the main function of the badge tested, I could power off both devices. Since E-ink does not need power to display something, I have decided to also add a custom power off display:
<p align="center"><img src="./images/sw-poweroff.jpg" width="80%"></p>

<p align="center"><img src="./images/sw-poweroff-2.jpg" width="80%"></p>
With that, both the hardware, and the software part of the project was complete.

# Next steps
While I have originally designed this badge for the Autodesk University 2027 Product contest, I can imagine many use cases where a portable Linux computer with an E-ink display may be handy. In the future, I want to add more functionality to the display beyond being used as a conference badge. Displaying metrics, running programs, or even a terminal should be possible.

# A note on licenses
All third-party brands (including brand names, logos, trademarks and icons) remain the property of their respective owners. 
