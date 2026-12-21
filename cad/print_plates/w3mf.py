import zipfile, io
def write_3mf(path, items):
    o=io.StringIO()
    o.write('<?xml version="1.0" encoding="UTF-8"?>\n<model unit="millimeter" xml:lang="en-US" xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02">\n<resources>\n')
    for i,(n,m) in enumerate(items,1):
        o.write(f'<object id="{i}" name="{n}" type="model"><mesh><vertices>\n')
        o.write("".join(f'<vertex x="{x:.4f}" y="{y:.4f}" z="{z:.4f}"/>\n' for x,y,z in m.vertices))
        o.write('</vertices><triangles>\n')
        o.write("".join(f'<triangle v1="{a}" v2="{b}" v3="{c}"/>\n' for a,b,c in m.faces))
        o.write('</triangles></mesh></object>\n')
    o.write('</resources>\n<build>\n'+"".join(f'<item objectid="{i}"/>\n' for i in range(1,len(items)+1))+'</build>\n</model>\n')
    with zipfile.ZipFile(path,"w",zipfile.ZIP_DEFLATED) as z:
        z.writestr("[Content_Types].xml",'<?xml version="1.0" encoding="UTF-8"?>\n<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="model" ContentType="application/vnd.ms-package.3dmanufacturing-3dmodel+xml"/></Types>')
        z.writestr("_rels/.rels",'<?xml version="1.0" encoding="UTF-8"?>\n<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Target="/3D/3dmodel.model" Id="rel0" Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/></Relationships>')
        z.writestr("3D/3dmodel.model",o.getvalue())
