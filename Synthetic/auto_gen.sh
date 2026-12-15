#[1] peak interval
#[2] skew factor (0.1 = uniform)
#[3] load operation num
#[4] run operation num
#[5] read/write ratio
#[6] seed 

# Create the workload you want to configure and append it below.

python3 workload_generator.py -p 8 -s 0.1 --load-ops 300000000 --run-ops 300000000 --mix "insert=0,read=100,delete=0" --seed 42   
python3 workload_generator.py -p 8 -s 0.4 --load-ops 300000000 --run-ops 300000000 --mix "insert=0,read=100,delete=0" --seed 42   

