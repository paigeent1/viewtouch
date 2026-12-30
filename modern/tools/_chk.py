import subprocess,re
from pypdf import PdfReader
F='/tmp/out.pdf'; r=PdfReader(F)
bad=[x.title for x in r.outline if not isinstance(x,list) and re.match(r'\d+\.',x.title) and x.title.split('.',1)[1].strip()[:20] not in ' '.join(r.pages[r.get_destination_page_number(x)].extract_text().split())]
print('panel misses:',bad)
o=subprocess.run(['pdftotext','-bbox',F,'-'],capture_output=True,text=True).stdout
g=[];nf=[]
for i,p in enumerate(o.split('<page ')[1:],1):
    w=[(float(a),float(b),t) for a,b,t in re.findall(r'yMin="([\d.]+)" xMax="[\d.]+" yMax="([\d.]+)">([^<]*)<',p)]
    f=[a for a,b,t in w if t=='261229' and a>740]
    if not f: nf.append(i)
    else:
        body=[b for a,b,t in w if a<f[0]-4]
        if body: g.append((round(f[0]-max(body),1),i))
print('no footer:',nf,'tightest gaps',sorted(g)[:5])
