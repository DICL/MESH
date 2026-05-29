#[1] peak interval
#[2] skew factor (0.1 = uniform)
#[3] load operation num
#[4] run operation num
#[5] read/write ratio
#[6] seed 

python3 workload_generator.py -p 8 -s 0.1 --load-ops 300000000 --run-ops 300000000 --mix "insert=0,read=100,delete=0" --seed 42   
python3 workload_generator.py -p 8 -s 0.2 --load-ops 300000000 --run-ops 300000000 --mix "insert=0,read=100,delete=0" --seed 42   
python3 workload_generator.py -p 8 -s 0.3 --load-ops 300000000 --run-ops 300000000 --mix "insert=0,read=100,delete=0" --seed 42   
#python3 workload_generator.py -p 8 -s 0.4 --load-ops 300000000 --run-ops 300000000 --mix "insert=0,read=100,delete=0" --seed 42   
python3 workload_generator.py -p 8 -s 0.5 --load-ops 300000000 --run-ops 300000000 --mix "insert=0,read=100,delete=0" --seed 42   
# Insert-only (Uniform)
#python3 workload_generator.py -p 8 -s 0.1 --load-ops 0 --run-ops 300000000 --mix "insert=100,read=0,delete=0" --seed 42
# Search-only (Uniform)
#python3 workload_generator.py -p 8 -s 0.4 --load-ops 200000000 --run-ops 200000000 --mix "insert=30,read=70,delete=0" --seed 42   
# Write-heavy (Uniform)
#python3 workload_generator.py -p 8 -s 0.1 --load-ops 90000000 --run-ops 300000000 --mix "insert=70,read=30,delete=0" --seed 42
# Balanced (Uniform)
#python3 workload_generator.py -p 8 -s 0.1 --load-ops 150000000 --run-ops 300000000 --mix "insert=50,read=50,delete=0" --seed 42
# Read-heavy (Uniform)
#python3 workload_generator.py -p 8 -s 0.1 --load-ops 210000000 --run-ops 300000000 --mix "insert=30,read=70,delete=0" --seed 42

# Insert-only (Skewed)
#python3 workload_generator.py -p 8 -s 0.4 --load-ops 0 --run-ops 300000000 --mix "insert=100,read=0,delete=0" --seed 42
# Search-only (Skewed)
#python3 workload_generator.py -p 8 -s 0.4 --load-ops 300000000 --run-ops 300000000 --mix "insert=0,read=100,delete=0" --seed 42
# Write-heavy (Skewed)
#python3 workload_generator.py -p 8 -s 0.4 --load-ops 90000000 --run-ops 300000000 --mix "insert=70,read=30,delete=0" --seed 42
# Balanced (Skewed)
#python3 workload_generator.py -p 8 -s 0.4 --load-ops 150000000 --run-ops 300000000 --mix "insert=50,read=50,delete=0" --seed 42
# Read-heavy (Skewed)
#python3 workload_generator.py -p 8 -s 0.4 --load-ops 210000000 --run-ops 300000000 --mix "insert=30,read=70,delete=0" --seed 42

