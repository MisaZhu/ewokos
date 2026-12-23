import { mount } from "nsh";
import { Window } from "nsh/desktop";
import { Documents } from "./documents";

function App() { return <Documents kind="images"/>; }
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
