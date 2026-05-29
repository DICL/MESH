#!/bin/bash

# Loop from CPU 0 to CPU 40 and set scaling_governor to performance
for cpu in {0..95}
do
    echo "Setting CPU $cpu to performance mode"
    echo performance > /sys/devices/system/cpu/cpu$cpu/cpufreq/scaling_governor
done

echo "All CPUs set to performance mode."

