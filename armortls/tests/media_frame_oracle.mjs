// SPDX-License-Identifier: AGPL-3.0-or-later
// Run the pinned engine's actual signed sender and datagram receiver. The
// fixture injects its identities, group and codec sinks; no call UI runs.
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { createPrivateKey, createPublicKey } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';
import { firstParty, room } from './media_pairwise_oracle.mjs';

const checkout = process.argv[2];
const pin = 'd32dae705b199326cfe43a2b9664bd075488d577';
const read = name => execFileSync('git', ['-C',checkout,'show',pin+':src/lib/cadence-media/'+name+'.ts'], {encoding:'utf8'}).replaceAll('\r\n','\n');
const engine = read('MediaEngine');
function section(src, start, terminal) {
    const first=src.indexOf(start), last=src.indexOf(terminal, first);
    assert.ok(first>=0 && last>first);
    return src.slice(first,last+terminal.length);
}
const codec = read('cadenceFrame').replace(/^export /gm,'');
const source = [codec, section(read('mediaStream'),'function mediaStreamId(','\n}'),
    section(engine,'const WS_BAND_AUDIO','const MEDIA_SIGNATURE_BYTES = 64;'),
    section(engine,'function mediaE2eeAad(','\n}'),
    section(engine,'function mediaFrameSignatureTranscript(','\n}'),
    'class Engine {',section(engine,'  private sendFrame(','\n  }'),
    section(engine,'  private handleMediaDatagram(','\n  }'),'}'].join('\n');
const toB64url = b => Buffer.from(b).toString('base64url');
const {Engine, encodeCadenceFrame, mediaStreamId} = Function('toB64url', stripTypeScriptTypes(source) + '\nreturn {Engine, encodeCadenceFrame, mediaStreamId}')(toB64url);
const {group, a} = await firstParty(checkout);
group.sendIvPrefix.set(Uint8Array.from({length:8},(_,i)=>0x30+i));
const sk = createPrivateKey({key:Buffer.concat([Buffer.from('302e020100300506032b657004220420','hex'),Buffer.alloc(32,0x42)]),format:'der',type:'pkcs8'});
const secret = await crypto.subtle.importKey('pkcs8',sk.export({format:'der',type:'pkcs8'}),'Ed25519',false,['sign']);
const publicKey = await crypto.subtle.importKey('spki',createPublicKey(sk).export({format:'der',type:'spki'}),'Ed25519',false,['verify']);
const sender = Object.assign(new Engine(),{
    activeRoom:room, wsMyNick:a.nick, mediaAttachmentId:a.attachment,
    client:{}, wsMediaKey:{}, mooringGroupKey:group, mediaE2eeEpoch:7, mediaE2eeGeneration:1,
    callGuard:{capture:()=>1,isCurrent:()=>true}, identityContext:()=>({}),
    identityAdapter:{signFrame:async (_,msg)=>new Uint8Array(await crypto.subtle.sign('Ed25519',secret,msg))},
});
const receiver=Object.assign(new Engine(),{
    activeRoom:room, mooringGroupKey:group, mediaE2eeEpoch:7, mediaE2eeGeneration:1,
    streamRouter:{resolve(id){return ['audio','video'].some(k=>mediaStreamId(room,a.nick,k)===id)?{nick:a.nick}:null;}},
    peerMediaSigningKeys:new Map([[a.tuple,publicKey]]),
});
const hex = arr=>Buffer.from(arr).toString('hex');
const native = process.argv[3]==='--native' ? process.argv[4] : undefined;
const nativeFrames = native ? execFileSync(native,['seal-all'],{encoding:'utf8',timeout:10000}).trim().split(/\r?\n/).map(value=>Buffer.from(value,'hex')) : [];
if(native) assert.equal(nativeFrames.length,3);
function bounded(start) {
    return new Promise((resolve,reject)=>{
        const to=setTimeout(()=>reject(Error('Timed out waiting for pinned media engine')),3000);
        start(result=>{clearTimeout(to);resolve(result);}, err=>{clearTimeout(to);reject(err);});
    });
}
const vectors=[];
for (const [i,tag] of ['AUDIO','FRAME','KEYFRAME'].entries()) {
    const kind=tag==='AUDIO'?'audio':'video', keyframe=tag==='KEYFRAME';
    const expected=Uint8Array.from({length:11+i},(_,j)=>(17*i+j*23)&255);
    const payload=await bounded((accept,fail)=>{
        sender.reportMediaE2ee=()=>fail(Error('Pinned sender refused fixture'));
        sender.sendFrame=(_,protectedType,data)=>{
            assert.equal(protectedType,['E2EE_AUDIO','E2EE_VIDEO','E2EE_KEYFRAME'][i]);accept(data);
        };
        Engine.prototype.sendFrame.call(sender,room,tag,expected);
    });
    const header={bandId:i?67:66,codec:i?2:1,keyframe,streamId:mediaStreamId(room,a.nick,kind),sequence:i,timestamp:123};
    vectors.push({kind:tag, stream:header.streamId, plaintext:hex(expected), payload:hex(payload)});
    if(native) {
        assert.equal(execFileSync(native,['open',tag,hex(payload)],{encoding:'utf8',timeout:10000}),hex(expected));
        const freshlySealed=nativeFrames[i];
        assert.equal(freshlySealed.readUInt32BE(24),i);
        assert.deepEqual(freshlySealed.subarray(16,24),nativeFrames[0].subarray(16,24));
        const deliver=input=>bounded((accept,fail)=>{
            receiver.registry={getOrCreate:()=>({}),decodeAudio:(_,data)=>accept(data),decodeVideo:(_,data,label)=>{assert.equal(label,tag);accept(data);}};
            receiver.reportMediaE2ee=(ok)=>{if(!ok)fail(Error('Pinned receiver rejected native frame'));};
            receiver.handleMediaDatagram(encodeCadenceFrame({...header,payload:input}));
        });
        const tampered=Buffer.from(freshlySealed);
        tampered[tampered.length-1]^=1;
        await assert.rejects(deliver(tampered), /Pinned receiver rejected/);
        assert.deepEqual(await deliver(freshlySealed),expected);
        await assert.rejects(deliver(freshlySealed), /Pinned receiver rejected/);
    }
}
if(process.argv[3]==='--print-vector') console.log(JSON.stringify(vectors,null,2));
else {
    assert.deepEqual(vectors,JSON.parse(readFileSync(new URL('./media_frame_v2.json',import.meta.url))));
    console.log('Pinned audio, video delta and video keyframe signed payloads matched.'+(native?' Native and first-party frame engines opened each other’s payloads.':''));
}
