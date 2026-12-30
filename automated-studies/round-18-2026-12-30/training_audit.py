"""Measure matched audit controls for the observed development sensitivity."""
from run import ablation, parents, run

if __name__ == '__main__':
    run([('training',p+'_'+a,'cactu_s3477',seed) for p in parents
         for a in ablation for seed in (180011,180012)],'training-audit')
