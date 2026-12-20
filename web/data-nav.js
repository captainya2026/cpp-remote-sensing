const links=[...document.querySelectorAll('.data-pane nav a')];
const frame=document.querySelector('.data-pane iframe');
function showView(){
 const active=links.find(link=>link.hash===location.hash)||links[0];
 for(const link of links){
  if(link===active)link.setAttribute('aria-current','page');
  else link.removeAttribute('aria-current');
 }
 frame.title=active.textContent;
 frame.src=active.dataset.src;
}
window.addEventListener('hashchange',showView);
showView();
