"""输出一个 217 手合法未终局、尚余八格的诊断盘；不用于估计胜率。"""
import itertools
import json


def fixture():
    holes={(7,7),(0,0),(13,14),(3,11),(3,0),(12,13),(2,8),(5,3)}
    sides=[[],[]]
    for y in range(15):
        for x in range(15):
            if (x,y) not in holes: sides[int((x+2*y)%4>=2)].append([x,y])
    moves=[p for pair in itertools.zip_longest(*sides) for p in pair if p is not None]
    return [{"id":"eight-spaces","family":"synthetic","moves":moves}]


if __name__=="__main__": print(json.dumps(fixture()))
