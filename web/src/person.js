// This session's alphabet is an in-memory legend, never a name or an account.
// Keep the first clean descriptor fixed so that a series of weak matches can't
// gradually replace someone with another face.
export function createGallery() {
  const profiles=[];
  let previous=new Set();
  function cut() { previous.clear(); }
  return {
    cut,
    clear() {
      cut();
      for(const profile of profiles) profile.fill(0);
      profiles.length=0;
    },
    observe(features) {
      const matches=features.map(feature=>{
        if (!feature) return -1;
        let first=-1,second=-1,id=-1;
        profiles.forEach((profile,i)=>{
          let similarity=0;
          for(let j=0;j<feature.length;j++) similarity+=profile[j]*feature[j];
          if(similarity>first) { second=first; first=similarity; id=i; }
          else second=Math.max(second,similarity);
        });
        if (first<.35 && profiles.length<26) return profiles.push(feature.slice())-1;
        if (first<.58 || first-second<.12) return -1;
        return id;
      });
      const seen=new Set();
      const labels=matches.map(id=>{
        if (id<0 || matches.indexOf(id)!==matches.lastIndexOf(id)) return null;
        seen.add(id);
        return previous.has(id) ? String.fromCharCode(65+id) : null;
      });
      previous=seen;
      return labels;
    }
  };
}
