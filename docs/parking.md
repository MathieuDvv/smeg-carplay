# Parking sensors

The car has no camera. It shows a drawing of the car with coloured bars and beeps. That display belongs to the original application, which keeps running underneath CarPlay. It only needs the screen.

1. At the start the module remembers how the display unit was set up. That is the original picture.
2. Ten times per second it looks at the rear sensor state that the original application has already decoded in its own memory. It only reads, and takes no message away.
3. When the sensors become active, the module gives the display unit back its original settings. The parking picture appears at once. CarPlay goes on drawing into its own invisible buffers.
4. When they are no longer active, CarPlay's latest picture returns.

The beeps come from the original system and are not touched.

## The weak point

The module finds the state at a fixed address, which is only right for firmware **SMEG5.4.B.R8**. It checks a known value at the start and the type of the object at every look. If anything is different it does nothing, and CarPlay stays on the screen while you reverse.

> [!WARNING]
> Check this yourself, parked, before you rely on it: start CarPlay, engage reverse, and see whether the sensor display appears. Sensors are an aid. Look around the car.

If the car was started with the key in, the original application is not running and there is no parking display at all.
