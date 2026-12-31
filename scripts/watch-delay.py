"""Con qué retraso ve y oye cada dispositivo conectado, contado por él mismo. Uso: watch-delay.py IP SEGUNDOS"""
import re,sys,time,urllib.request
from collections import defaultdict
host,secs=sys.argv[1],int(sys.argv[2]); rows=defaultdict(list)
for _ in range(secs):
    try: t=urllib.request.urlopen(f"http://{host}/estado",timeout=3).read().decode()
    except OSError as e: print('sin respuesta',e); time.sleep(1); continue
    for m in re.finditer(r"(\d+): imagen (\d+) ms, sonido (\d+), reserva (\d+), (\d+) fps, saltos (\d+)",t): rows[m[1]].append([int(m[i]) for i in range(2,7)])
    time.sleep(1)
def line(name,x): x=sorted(x); return f"{name} mediana {x[len(x)//2]}, 90% {x[int(len(x)*.9)]}, máx {x[-1]}"
for k,r in rows.items():
    skew=[abs(x[1]-x[0]) for x in r if x[0] and x[1]]
    print(f"receptor {k}, {len(r)} s:",line('imagen',[x[0] for x in r]),'|',line('sonido',[x[1] for x in r]),'|',line('reserva',[x[2] for x in r]),'|',line('desfase',skew or [0]),'| fps',line('',[x[3] for x in r]),'| saltos',r[-1][4])
    print('  imagen/sonido:',' '.join(f"{x[0]}/{x[1]}" for x in r[::3]))
