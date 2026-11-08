import SwaggerParser from '@apidevtools/swagger-parser';
import {Parser} from '@asyncapi/parser';
import {readFile} from 'node:fs/promises';
import {fileURLToPath} from 'node:url';

const openapi=new URL('../docs/openapi.yaml',import.meta.url);
const asyncapi=new URL('../docs/asyncapi.yaml',import.meta.url);
await SwaggerParser.validate(fileURLToPath(openapi));
const {document,diagnostics}=await new Parser().parse(await readFile(asyncapi,'utf8'),{source:fileURLToPath(asyncapi)});
const errors=diagnostics.filter(d=>d.severity===0);
if(!document||errors.length){
  for(const d of errors)console.error(`${d.code}: ${d.message} (${d.path?.join('.')})`);
  throw new Error('AsyncAPI contract validation failed');
}
console.log(`OpenAPI 3.1 and AsyncAPI 3.0 validated; ${diagnostics.length} non-error style diagnostics.`);
