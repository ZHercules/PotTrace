import assert from "node:assert/strict";
import test from "node:test";
import { createGallery } from "../src/person.js";
import { displayPoints } from "../src/mesh.js";

const a = [1,0], b=[0,1];
test("identity confirmation survives seeks but not movie changes, ties fail closed", () => {
  const gallery=createGallery();
  assert.deepEqual(gallery.observe([a]),[null]);
  assert.deepEqual(gallery.observe([a]),["A"]);
  assert.deepEqual(gallery.observe([]),[]);
  assert.deepEqual(gallery.observe([b]),[null]);
  assert.deepEqual(gallery.observe([b]),["B"]);
  assert.deepEqual(gallery.observe([a,b]),[null,"B"]);
  assert.deepEqual(gallery.observe([a,b]),["A","B"]);
  gallery.cut();
  assert.deepEqual(gallery.observe([b,a]),[null,null]);
  assert.deepEqual(gallery.observe([b,a]),["B","A"]);
  assert.deepEqual(gallery.observe([[.7,.7],null]),[null,null]);
  assert.deepEqual(gallery.observe([a,a]),[null,null]);
  assert.deepEqual(gallery.observe([a]),[null]);
  gallery.clear();
  assert.deepEqual(gallery.observe([b]),[null]);
  assert.deepEqual(gallery.observe([b]),["A"]);
});
test("displayed mesh inverts the retouch shader for hit testing",()=>{
  const region={points:[.5,.5],geometry:{head:[50,50,20,0],eyes:[40,40,60,40],
    span:20,jaw:[35,60,65,60],confidence:1},brushes:[50,50,20,0],pushes:[-3,0]};
  const p=displayPoints(region,{width:100,height:100},{slim:0,eyes:0,smallFace:0,smallHead:0});
  assert.ok(p[0]>.52 && p[0]<.54);
  assert.equal(p[1],.5);
});
