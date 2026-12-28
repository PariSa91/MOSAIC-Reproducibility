from run import *

seeds=[100021,100022,100023,*range(110101,110107)]
jobs=[('development','11021123_'+code,'mcf_s',seed)
      for seed in seeds for code in ['off','raw','gate']]
run(jobs,'seed-diagnostic')
