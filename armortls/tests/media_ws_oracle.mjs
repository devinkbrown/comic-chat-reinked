// SPDX-License-Identifier: AGPL-3.0-or-later
// Compare native bytes with the actual pinned browser frame encoder and MAC.
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {readFileSync} from 'node:fs';
import {stripTypeScriptTypes} from 'node:module';
import {pathToFileURL} from 'node:url';
const pin='d32dae705b199326cfe43a2b9664bd075488d577';
const vectors=JSON.parse(readFileSync(new URL('./media_frame_v2.json',import.meta.url)));
function upstream(checkout) {
    const get=name=>execFileSync('git',['-C',checkout,'show',pin+':src/lib/cadence-media/'+name+'.ts'],{encoding:'utf8'}).replace(/^export /gm,'');
    const code=get('cadenceFrame')+'\n'+get('mediaMac');
    return Function(stripTypeScriptTypes(code)+'\nreturn {encodeCadenceFrame,decodeCadenceFrame,importMediaMacKey,appendMediaMac,verifyMediaMac}')();
}
const run=(peer,mode,actor,kind,input)=>execFileSync(peer,[mode,actor,kind],{input,timeout:5000});
async function compare(browser,peer,key,entry) {
    const inner=Buffer.from(entry.payload,'hex');
    const datagram=run(peer,'wrap','alice',entry.kind,Buffer.concat([key,inner]));
    const body=browser.encodeCadenceFrame({bandId:entry.kind==='AUDIO'?66:67,codec:entry.kind==='AUDIO'?1:2,
        keyframe:entry.kind==='KEYFRAME',streamId:entry.stream,sequence:7,timestamp:9000,payload:inner});
    const cryptoKey=await browser.importMediaMacKey(key);
    const expected=Buffer.from(await browser.appendMediaMac(cryptoKey,body));
    assert.ok(datagram.equals(expected),'native and pinned WSS encoders differ');
    assert.ok(Buffer.from(await browser.verifyMediaMac(cryptoKey,datagram)).equals(Buffer.from(body)));
    assert.ok(Buffer.from(browser.decodeCadenceFrame(datagram).payload).equals(inner));
    return datagram;
}
export async function verifyBinaryRelay(checkout,peer,alice,bob) {
    const browser=upstream(checkout);
    const key=await browser.importMediaMacKey(alice.mac);
    const audio=vectors[0];
    const valid=await compare(browser,peer,alice.mac,audio);
    const body=valid.subarray(0,-16);
    // Each rejected fixture is followed by an explicitly accepted marker.
    // One 404 demonstrates daemon refusal. All rejected bytes would otherwise
    // appear before the next marker on the receiver's ordered WSS socket.
    const wrongTag=Buffer.from(valid);wrongTag[wrongTag.length-1]^=1;
    alice.send(wrongTag);
    await alice.until(' 404 ');
    const wrongStream=Buffer.from(body);wrongStream[5]^=1;
    const wrongAttachment=Buffer.from(body);wrongAttachment[23]^=1;
    const otherParticipantKey=await browser.importMediaMacKey(bob.mac);
    const video=await compare(browser,peer,alice.mac,vectors[1]);
    for (const rejected of [body, valid.subarray(0,-1), await browser.appendMediaMac(key,wrongStream),
        await browser.appendMediaMac(key,wrongAttachment), await browser.appendMediaMac(otherParticipantKey,body),video]) alice.send(rejected);
    alice.send(valid);
    const received=await bob.receiveBinary();
    assert.ok(valid.equals(received),'daemon forwarded an unexpected datagram');
    // The relay leaves end-to-end replay control to the recipient.
    alice.send(valid);
    const repeated=await bob.receiveBinary();
    assert.ok(valid.equals(repeated));
    assert.ok(run(peer,'open-pair','alice','AUDIO',Buffer.concat([received,repeated])).equals(Buffer.from(audio.plaintext,'hex')));
    const response=Buffer.from('test-only encoded reply');
    const outgoing=run(peer,'seal','bob','AUDIO',Buffer.concat([bob.mac,response]));
    assert.ok(await browser.verifyMediaMac(otherParticipantKey,outgoing));
    assert.equal(await browser.verifyMediaMac(key,outgoing),null);
    bob.send(outgoing);
    const returned=await alice.receiveBinary();
    assert.ok(outgoing.equals(returned));
    assert.ok(run(peer,'open-replay','bob','AUDIO',returned).equals(response));
    console.log('Pinned WSS relay delivered signed audio in both directions, forwarded byte-identical retransmission, and rejected malformed, unsigned, wrong-key, wrong-stream, wrong-attachment and unauthorized-video datagrams.');
}
if(process.argv[1] && import.meta.url===pathToFileURL(process.argv[1]).href) {
    const browser=upstream(process.argv[2]);
    const key=Buffer.from('1d4bbde57332c226590945e5a94259b4befe68264f6eeee864fe5adb741c2f0b','hex');
    for(const entry of vectors) await compare(browser,process.argv[3],key,entry);
    console.log('Complete authenticated WSS audio, video delta and video keyframe matched the pinned first-party encoder byte for byte.');
}
