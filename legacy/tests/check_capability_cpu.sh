# Cek CPU capacity (big vs little)
for i in {0..7}; do
  CAP=$(cat /sys/devices/system/cpu/cpu$i/cpu_capacity 2>/dev/null || echo "N/A")
  echo "CPU $i: capacity=$CAP"
done

# Cek governor saat ini
for i in {0..7}; do
  GOV=$(cat /sys/devices/system/cpu/cpu$i/cpufreq/scaling_governor 2>/dev/null || echo "N/A")
  echo "CPU $i: governor=$GOV"
done
