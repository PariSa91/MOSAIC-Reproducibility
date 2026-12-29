from pathlib import Path
import pandas as pd
import numpy as np
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt

def main():
    p=Path(__file__).resolve().parent
    data=pd.read_csv(p/'proposals.csv')
    fig,axes=plt.subplots(2,2,figsize=(10,6),sharex=True,sharey=True,layout='constrained')
    for ax,(arm,group) in zip(axes.flat,data.groupby('arm',sort=False)):
        ax.axhline(0,linewidth=.7,color='.6')
        for seed,g in group.groupby('seed'):
            value=(g.score-1)*100
            ax.plot(g.step,value,marker='.',alpha=.8,label=str(seed))
            ax.scatter(g.step[value.isna()],np.full(value.isna().sum(),-.5),marker='x',color='red')
        ax.set_title(arm)
        ax.set_xlabel('Proposal iteration')
        ax.set_ylabel('Measured training objective above LRU (%)')
        ax.legend(frameon=False,title='Search seed')
    fig.savefig(p/'search-objectives.pdf')
    fig.savefig(p/'search-objectives.png',dpi=145)
if __name__=='__main__':main()
